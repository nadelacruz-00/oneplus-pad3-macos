<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
# Architecture

[中文](ARCHITECTURE.md)

```text
Linux host
│  Inputs: macOS, SDKs and KDK obtained from Apple, plus this repository
│
├─▶ tools/build    builds the bundle (personal use only, not redistributable)
└─▶ tools/install  writes the macOS partitions over USB
                       │
                       ▼
OnePlus Pad 2 Pro starts
│  Stock bootloaders (XBL → ABL, unlocked, unmodified); the stock Gunyah hypervisor stays at EL2
│
└─▶ boot_a Stage 0
     ├─▶ Stock Android kernel (layouts with Android, via request or charger/recovery mode)
     └─▶ Board UEFI → UniXNU boot menu on macos_esp (UniXNU.efi)
          ├─▶ Ubuntu: loads kernel from linux_rootfs via Ext4Dxe with live FDT transplant
          └─▶ macOS: DarwinBoot reads BOOT.BIN from the ESP
               └─▶ XNU kernel: Apple's open-source kernel plus this project's patches, at EL1
                    └─▶ Native drivers: display, GPU, storage, touch, stylus, keyboard, Wi‑Fi, audio, sensors, power, cameras
                         └─▶ macOS desktop

Partitions: Android (16 GiB) │ Linux (optional) │ macOS: ESP · system volume · Data
```

## Repository layout and where changes go

The stock boot chain (XBL / TZ / Gunyah → unlocked ABL) stays unmodified; Gunyah stays at EL2, so this system runs a 4 KiB-page XNU kernel built from published source at EL1. Each layer and type of change belongs in one place:

| Layer / change | Location | Boundary and notes |
| --- | --- | --- |
| Board UEFI and boot menu | `firmware/` | Board UEFI patches and the `UniXNU.efi` boot manager; stock XBL/TZ/Gunyah/ABL are untouched |
| Bootloader and device tree | `boot/` | Stage 0, DarwinBoot and Apple device-tree generation from board parameters |
| Board parameters | `boards/<board>/board.toml` | Single source of truth for fixed addresses, GPIOs, buses, voltages and timings; never constants in shared code |
| XNU kernel (EL1, 4 KiB pages) | `kernel/patches/<xnu version>/` | One topic-named patch per change; order comes solely from `series` |
| SoC drivers and shared infrastructure | `drivers/soc/`, `drivers/common/` | `drivers/soc/` depends only on SM8750; cross-driver shared helpers live in `drivers/common/` |
| Board-specific device drivers | `drivers/board/<board>/` | Drivers for parts present on one board only |
| macOS userland and project image | `userland/`, `image/` | Userland tools, graphics stack patches and the read-only project overlay image |
| External inputs and host tooling | `pins/`, `tools/` | New external inputs go in `pins/` with URL, version and SHA-256; build, install and check scripts live in `tools/` |

Hardware addresses, timings and power sequences follow this tablet's mainline Linux drivers and device tree as readable specifications, without carrying over vendor or Android software limits.

## Five-plane modular architecture

The kernel, drivers, and userland integration are organized into five modular planes with one-way dependencies and explicit contracts:

| Plane | Scope | Core contract and invariants |
| --- | --- | --- |
| Plane 1: Board Contract & Boot Handoff | `boards/<board>/board.toml`, `boot/`, `firmware/` | `board.toml` is the single source of truth for addresses, GPIOs, buses, voltages, and timings; Stage 0, the PMIC SDAM2 cross-reset mailbox, board UEFI / `UniXNU.efi`, and `DarwinBoot` synthesize the Apple Device Tree and hand off to EL1 while leaving stock XBL/TZ/Gunyah/ABL untouched |
| Plane 2: Kernel Core & Darwin 26 ABI Boundary | `kernel/patches/<xnu version>/` | EL1 4 KiB-page XNU patch series (bijective with `series`); full Darwin 26 / macOS 27.3 syscall, descriptor, and IOKit KPI/vtable parity; callers are authenticated strictly by UID or entitlement, never by process name or blanket sandbox grants |
| Plane 3: SoC Interconnect, Power, Thermal & Scheduler Closed-Loop Plane | `drivers/common/`, `drivers/soc/{thermal,power,adsp}/`, `kernel/` | Unified RPMh active/sleep TCS cache, PDC wakeup routing, LLCC and stage-1 SMMU isolation; runqueue/QoS-driven CPU/GMU DVFS, closed-loop junction/skin thermal control bridged to macOS thermal notifications, SUPERVOOC/PPS dual-pump charging with bounded idle latency holds, and `s2idle` rail collapse |
| Plane 4: Unified Graphics, Display & Media Pipeline | `drivers/soc/{gpu,display,dp,video,camera}/`, `userland/{turnip,metal}/` | Built around four explicit primitives: `FenceTimeline` (monotonic 64-bit fence retirement, read-only shared memstore, and IRQ wakeups with no untimed driver `assert_wait`), `SwapChain` (hardware VSync, multi-pipe DPU scanout, and HiDPI scaling), `GpuVm` (coherent stage-1 SMMU virtual memory and deterministic capacity reclamation), and `ZeroCopySurface` (direct `IOSurface` sharing across Adreno 830 / Turnip / Metal, DPU, and Iris VPU 3.5 VideoToolbox) |
| Plane 5: Stock Userland Integration & Zero-Modification Policy | `image/`, `userland/` | The Apple system volume on `macos_root` stays unmodified and read-only; all project frameworks, daemons, firmware files, and signed utilities ship exclusively in the read-only Project overlay image and trust cache inside `BOOT.BIN`, integrating with stock macOS services through standard OS contracts |

### De-patchification rule

Patch files under `drivers/` (such as `drivers/**/patches/` and subsystem `.patch` files) are frozen as thin call-out glue against pinned upstream checkouts until the corresponding driver is promoted to an in-tree source directory. A driver imported as an upstream tree keeps the upstream files at their paths (without the leading `package/`) in its module directory, with an `ORIGIN.toml` at the root naming the upstream commit; the history after the import commit is all of this project's change, made in the source itself, and `tools/upstream-diff` shows and three-way merges later upstream commits. The Metal frontend and plugin entry point under `userland/metal/` are such imported trees as well; the metal2vulkan translator they use is a large third-party project kept out of the repository, and this project's changes to it are one patch series in `userland/metal/patches/`, ordered only by `series`. All new state machines, protocols, hardware control logic, and policies must be written as standalone C/C++ headers or translation units under `drivers/` and covered by `-Wall -Wextra -Werror` `ASan+UBSan` host unit tests registered in `tests/host-tests.toml`.

## Boot modes

| Mode | Entry | Use |
| --- | --- | --- |
| Temporary boot | `fastboot boot` from a computer | Development and testing; no boot partition is written |
| Single boot (`macos`) | Stage 0 + UEFI entry from `tools/boot-hook.py --no-android` in `boot_a` | Starts macOS by default; hold a Volume key at power-on to open the UniXNU menu |
| Multi-boot (`android-macos`, `linux-macos`, `android-linux-macos`) | Stage 0 entry from `tools/boot-hook.py` in `boot_a`, `UniXNU.efi` on the ESP | Unified boot menu switches across installed systems by default, `boot-switch next` or keys |

An unlocked bootloader, dedicated macOS partitions and locally built payloads are required; the small boot image alone is insufficient. The [build guide](BUILD.en.md) covers dependencies and system volume construction; start with the [installation guide](INSTALL.en.md) for a first installation.

### Temporary boot

With the tablet in fastboot, run on the computer:

```sh
fastboot -s DEVICE_SERIAL boot /path/to/macos-boot.img
```

The default development configuration resets after five minutes, returning to the installed system. The read-only configuration uses temporary Data; `--persistent-data` saves Data in the dedicated `macos_data` partition. With `--esp`, firmware reads `EFI/DARWIN/BOOT.BIN` from `macos_esp`.

### Stage 0 and unified boot manager

On the host, the installer builds `boot_a` with `tools/boot-hook.py` (`--android` preserves the stock Android v4 GKI kernel in place on layouts with Android; `--no-android` builds a standalone Stage 0 image), verifies a healthy default boot via `fastboot boot` first, and writes `boot_a` once. Everyday OS switching and upgrades never rewrite `boot_a`.

At power-on ABL enters Stage 0 (`boot/stage0/`): charger and recovery modes jump straight to the stock kernel when Android is present; otherwise Stage 0 checks the one-shot request kept across resets in PMIC SDAM2 (`0x50..0x57`) and the SPMI volume keys and enters embedded UEFI and `EFI/UniXNU/UniXNU.efi` on `macos_esp`. `UniXNU.efi` reads `EFI/UniXNU/unixnu.toml`: macOS boots from `EFI/DARWIN/BOOT.BIN`, Linux loads `/boot/erhai/` from `linux_rootfs` via `Ext4Dxe.efi` with live FDT calibration/memory transplant, and Android boots via Stage 0 on the next warm reset. Both macOS and Ubuntu support `boot-switch next` for a one-shot target; Ubuntu also provides `boot-switch list` and `boot-switch default` (`macos_esp` is read-only under macOS, which provides only `next` and `clear-attempts`).

### Boot guard and fallback

The continuing system is built with `--reset-after 0` and watched by both the kernel boot guard and Stage 0 attempt counter: if WindowServer has not executed 180 seconds after power-on, the kernel resets; once the desktop is up, `org.erhai.boot-healthy` runs `boot-switch clear-attempts`. After repeated unconfirmed boots, `UniXNU.efi` automatically prefers `BOOT.PREV.BIN` and `UniXNU.prev.efi` and pauses on the menu. Builds without `--reset-after 0` reset after 300 seconds by default.

## Storage

Internal storage uses four dedicated partitions:

| Partition | Type | Contents |
| --- | --- | --- |
| `macos_esp` | EFI System, FAT32, 1 GiB | `EFI/DARWIN/BOOT.BIN`, `VERSION`, plus other firmware and this tablet's calibration files |
| `macos_nvram` | Project-defined fixed GUID, 8 MiB | Reserved NVRAM backing partition; zeroed at installation, no runtime reader or writer yet |
| `macos_root` | Apple APFS | System volume (OS and SystemOS), at least 48 GiB (`macos_root_gib` in `boards/erhai/board.toml`) |
| `macos_data` | Apple APFS type | Data overlay; its initial contents are the Data seed inside `BOOT.BIN`, expanded by the driver |

`BOOT.BIN` holds the kernel collection, the Apple device tree, the Data seed, the project image and the trust cache. The project image carries the project's own components and is shown read-only over the project's own directories at boot, so they are replaced together when an upgrade replaces `BOOT.BIN`; see [building](BUILD.en.md#complete-desktop-build). UEFI identifies the read-only window by GPT type and the `macos_esp` name and reads `BOOT.BIN` from it.

See [Contributing: Sources, data and storage](../CONTRIBUTING.en.md#sources-data-and-storage) for storage write rules, and [Installation](INSTALL.en.md#preparation) for the four partition layouts and untouched stock partitions. Build outputs contain locally acquired Apple and stock components and are not distributed with the source.

## How each subsystem is implemented

| Subsystem | Reference | Implementation | Code |
| --- | --- | --- | --- |
| CPU, memory and thermal | macOS: XNU, `IOPlatformExpert`; Linux: `scmi-cpufreq`, `tsens-v2`, `qcom-spmi-adc5-gen3` | All eight CPU cores enabled; usable memory follows the target memory map, about 14.8 GiB on the 16 GB model (read from this tablet before building); PianoThermal reads hardware temperatures, scales frequency with load and keeps thermal protection | `kernel/`, `boot/darwin/`, `drivers/soc/thermal/` |
| System root volume | macOS: `IOBlockStorageDevice`; Linux: `ufs-qcom` | macOS is read from internal UFS storage | `drivers/soc/ufs/`, `drivers/common/ramblock/` |
| Display and graphics | macOS: Metal; Linux: `drm/msm`, Turnip | Rendered by the Adreno 830 GPU (Turnip) with native DPU zero-copy flips and neutral PCC color matrix; measured panel scan rate about 119.876 Hz (not an application frame-rate claim) | `drivers/soc/gpu/`, `drivers/soc/display/`, `userland/turnip/`, `userland/metal/` |
| Applications | macOS: XNU, AppKit | Command-line programs and AppKit graphical apps, including ad-hoc signed applications | `kernel/`, `image/` |
| Touchscreen | macOS: `IOHIDDevice`; Linux: `nt36536` | Controller initialization, firmware communication, native multi-touch HID input and the automatic `erhai-osk` on-screen keyboard | `drivers/board/erhai/touch/`, `userland/osk/` |
| Active pen | macOS: `IOHIDDevice`; Linux: `nt36536` | HID pen input, pressure, tilt and scan controls | `drivers/board/erhai/touch/`, `userland/stylus/` |
| Keyboard cover | macOS: `IOHIDDevice`; Linux: `oneplus-pogo-keyboard`, `hid-magicmouse` | Keyboard, media keys, Caps state synchronization and sleep quiescing; the cover MCU's touchpad switch is turned on at each control session; a separate HID child delivers five absolute slots and mechanical clicks in MT2 USB format through AppleMultitouchTrackpadHIDEventDriver and AppleMultitouchDevice to WindowServer for gesture recognition | `drivers/board/erhai/keyboard/` |
| Wi‑Fi | macOS: CoreWLAN; Linux: `ath12k` | PianoWifi, WCN7860 firmware, supplicant, desktop toggle and CoreWLAN join program; 5 GHz WPA2, association through the system interface, DHCP, DNS and HTTPS access | `drivers/soc/wifi/`, `userland/wifi-services/` |
| Bluetooth | macOS: `IOBluetooth`; Linux: `hci_qca` | WCN7860 firmware loaded from the stock `bluetooth_a` partition, connected through an in-kernel POSIX H4 UART compatibility shim to stock `BlueTool` and `bluetoothd` (Classic and BLE discovery, pairing and A2DP audio transport) | `drivers/soc/bluetooth/`, `userland/bt-probe/` |
| Sound | macOS: CoreAudio; Linux: `qdsp6`, `aw88261`, `wcd939x` | Native system audio output, six AW88261 amplifiers; ADSP firmware loaded read-only from the active slot's stock `modem_a`/`modem_b` partition; WCD9390 dual microphones with 48 kHz stereo recording | `drivers/soc/adsp/`, `drivers/soc/audio/`, `drivers/soc/audio-output/`, `drivers/soc/audio-input/` |
| Battery and charging | macOS: `IOPMPowerSource`; Linux: `qcom_battmgr`, `sc8547a` | System battery level, external power connection and net charging/discharging state; a charging path chosen by source: the stock SUPERVOOC charger and PPS charge directly through the two SC8547A charge pumps, standard PD and QC at a fixed 9 V, back to 5 V with a backoff when a path fails; cell supervision: full and recharge detection, charge voltage and current by temperature, over-voltage stop; the system stays awake while it charges | `drivers/soc/power/`, `drivers/soc/adsp/` |
| Backlight | Linux: `ktz8866` | System brightness control, synchronized dual backlights (two KTZ8868) and display off/on | `drivers/board/erhai/backlight/` |
| Sensors (auto-brightness and auto-rotation) | macOS: `IOHIDEventService` | Ambient-light sensor exposed as a native HID event service to CoreBrightness for automatic brightness; accelerometer-driven four-edge screen rotation with synchronized touch coordinate mapping | `drivers/soc/sensors/`, `drivers/soc/adsp/` |
| Sleep and wake | macOS: `IOPMrootDomain`; Linux: `pm8941-pwrkey` | `s2idle` system sleep with power-key, hall-lid and timer wake, plus automatic Wi‑Fi rejoin | `kernel/`, `drivers/board/erhai/input/`, `drivers/soc/power/` |
| USB-C | macOS: `IOUSBHostFamily`; Linux: `ucsi_glink`, `dwc3` | Type-C UCSI role notifications and xHCI host controller loan/return switching; CDC-NCM networking and kernel logs are on by default, while the USB root shell, input injection and `erhai-bt-probe` require `--development`, see [Security](../SECURITY.en.md) | `drivers/soc/usb/`, `drivers/soc/power/`, `userland/usb-shell/` |
| Video decoding | macOS: VideoToolbox; Linux: `qcom/iris` | Iris VPU 3.5 driver attached to VideoToolbox by default, H.264, HEVC, VP9 and AV1 decoded up to the hardware limits; Chrome 158 or earlier decodes in software; `sm8750-video-vt=0` returns to software decoding throughout | `drivers/soc/video/` |
| External displays | Linux: `drm/msm/dp`, `phy-qcom-qmp-combo` | USB-C port state is available; actual DP link training and external scanout remain unimplemented | `drivers/soc/dp/` |
| Cameras | macOS: AVFoundation; Linux: `qcom/camss`, `sc1300cs`, `sc820cs` | Fixed-focus front/rear PNG capture through `ErhaiCamera.app` / `erhai-camera`; autofocus, recording and system-wide camera interfaces are not provided | `drivers/soc/camera/`, `userland/camera/` |
| Torch | Linux: `leds-qcom-flash` | Rear four-channel on/off, 400 mA by default and up to 1000 mA; controlled with `erhai-torch` | `drivers/soc/torch/`, `userland/torch/` |

## Where the names come from

The OnePlus Pad 2 Pro's codename is `erhai`; drivers, board modules, firmware loaders and userland tools maintained directly in this repository use `Erhai` / `erhai-` (or `Ufs*`), and promoted SM8750 / Adreno 830 SoC-common drivers use `Sm8750` / `sm8750-` (or `Adreno830`).

Drivers imported as upstream trees (with an `ORIGIN.toml` in the directory), and a small set of unpromoted `.patch`-stacked drivers and kernel patches, keep the upstream `Piano` / `piano-` prefix (for example `PianoA830`, `PianoDpu`, `kern.piano_bootargs`). They come from Leo Zhang's [UniXNU-xiaomipad8pro](https://github.com/lenzhang/UniXNU-xiaomipad8pro), where `piano` is the Xiaomi Pad 8 Pro (also Snapdragon 8 Elite SM8750), so patch-stacked code keeps upstream symbols while tracking upstream fixes. Whenever a module is promoted into direct in-tree C++ source (`Sm8750Video`, `Sm8750Bluetooth`, `Sm8750Thermal`, `Sm8750Camera`, `Sm8750Dp`, `Sm8750Torch`, `ErhaiBacklight`), owned `Piano*` names are replaced as part of promotion. Sources and licences are in [NOTICE](../NOTICE).

### Layered naming standard

- **Unpromoted patch-stack freeze**: only drivers imported as upstream trees, unpromoted `.patch` driver stacks and `kernel/patches/` retain upstream `Piano*` / `piano-*` identifiers until promoted to direct in-tree source.
- **SoC-common code**: all in-tree promoted and newly added SM8750 / Adreno 830 SoC-common directories, classes, bundles and headers use `Sm8750*` / `Adreno830*` (`sm8750_*` / `adreno830_*`, `sm8750-*`).
- **Board modules, firmware loaders and userland**: all in-tree and newly added board drivers, UEFI helpers and CLI/GUI tools use `Erhai*` / `erhai-*` / `Ufs*`.
- **No legacy prefixes in-tree**: zero new `Piano*` / `piano-*` files or directories are permitted under `drivers/`, `userland/` or `firmware/`, and non-patch in-tree modules must not introduce `Piano*` classes, namespaces or kext descriptors.
