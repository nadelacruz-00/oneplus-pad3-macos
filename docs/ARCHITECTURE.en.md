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

Partitions: Android (16 GiB) │ Linux (optional) │ macOS: ESP · NVRAM · system disk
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
| Plane 5: Stock Userland Integration & Zero-Modification Policy | `image/`, `userland/` | The Apple System volume in the system disk on `macos` stays unmodified and read-only (only its volume group field is written); all project frameworks, daemons, firmware files, and signed utilities ship exclusively in the read-only Project overlay image and trust cache inside `BOOT.BIN`, integrating with stock macOS services through standard OS contracts |

### De-patchification rule

All drivers under `drivers/` are direct in-tree C/C++ sources rather than `.patch` stacks against external driver repositories, and the kernel-collection linker scripts live in-tree under `tools/build-support/kc/`. The few remaining imported upstream subtrees (`drivers/common/crypto/`, `image/apfs-tools/`, `userland/metal/NativeMetal/`, and `userland/metal/macOS-DroidVM/`) record their origin commit in a root `ORIGIN.toml`, are edited directly in-tree, and track upstream updates via `tools/upstream-diff`. Large third-party repositories (`metal2vulkan` and `Mesa`) remain out of tree and are patched through `userland/metal/patches/` and `userland/turnip/patches/` ordered strictly by `series`. All new state machines, protocols, hardware control logic, and policies must be written as standalone C/C++ headers or translation units under `drivers/` and covered by `-Wall -Wextra -Werror` `ASan+UBSan` host unit tests registered in `tests/host-tests.toml`.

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

The default development configuration resets after five minutes, returning to the installed system. `--persistent-data` reads and writes the whole system disk in its store on the `macos` partition. With `--esp`, firmware reads `EFI/DARWIN/BOOT.BIN` from `macos_esp`.

### Stage 0 and unified boot manager

On the host, the installer builds `boot_a` with `tools/boot-hook.py` (`--android` preserves the stock Android v4 GKI kernel in place on layouts with Android; `--no-android` builds a standalone Stage 0 image), verifies a healthy default boot via `fastboot boot` first, and writes `boot_a` once. Everyday OS switching and upgrades never rewrite `boot_a`.

At power-on ABL enters Stage 0 (`boot/stage0/`): charger and recovery modes jump straight to the stock kernel when Android is present; otherwise Stage 0 checks the one-shot request kept across resets in PMIC SDAM2 (`0x50..0x57`) and the SPMI volume keys and enters embedded UEFI and `EFI/UniXNU/UniXNU.efi` on `macos_esp`. `UniXNU.efi` reads `EFI/UniXNU/unixnu.toml`: macOS boots from `EFI/DARWIN/BOOT.BIN`, Linux loads `/boot/erhai/` from `linux_rootfs` via `Ext4Dxe.efi` with live FDT calibration/memory transplant, and Android boots via Stage 0 on the next warm reset. Both macOS and Ubuntu support `boot-switch next` for a one-shot target; Ubuntu also provides `boot-switch list` and `boot-switch default` (`macos_esp` is read-only under macOS, which provides only `next` and `clear-attempts`).

### Boot guard and fallback

The continuing system is built with `--reset-after 0` and watched by both the kernel boot guard and Stage 0 attempt counter: if WindowServer has not executed 180 seconds after power-on, the kernel resets; once the desktop is up, `org.erhai.boot-healthy` runs `boot-switch clear-attempts`. After repeated unconfirmed boots, `UniXNU.efi` automatically prefers `BOOT.PREV.BIN` and `UniXNU.prev.efi` and pauses on the menu. Builds without `--reset-after 0` reset after 300 seconds by default.

## Storage

Internal storage uses three dedicated partitions:

| Partition | Type | Contents |
| --- | --- | --- |
| `macos_esp` | EFI System, FAT32, 1 GiB | `EFI/DARWIN/BOOT.BIN`, `VERSION`, plus other firmware and this tablet's calibration files |
| `macos_nvram` | Project-defined fixed GUID, 8 MiB | Reserved NVRAM backing partition; zeroed at installation, no runtime reader or writer yet |
| `macos` | Apple APFS type | The store of the system disk, at least 64 GiB (`macos_gib` in `boards/erhai/board.toml`). The disk has Apple's layout: in its GPT an ISC container (xART, Hardware) and a main container (System, Data, Preboot, VM; System and Data in one volume group). The installer writes it in two images: first the store with its header block cleared (the bitmap and the pages that hold data), last the header block alone, so an installation stopped midway leaves no valid store; `BOOT.BIN` carries only an empty seed of its size |

`BOOT.BIN` holds the kernel collection, the Apple device tree, the system disk's empty seed, the project image and the trust cache. The project image carries the project's own components and is shown read-only over the project's own directories at boot, so they are replaced together when an upgrade replaces `BOOT.BIN`; see [building](BUILD.en.md#complete-desktop-build). UEFI identifies the read-only window by GPT type and the `macos_esp` name and reads `BOOT.BIN` from it.

See [Contributing: Sources, data and storage](../CONTRIBUTING.en.md#sources-data-and-storage) for storage write rules, and [Installation](INSTALL.en.md#preparation) for the four partition layouts and untouched stock partitions. Build outputs contain locally acquired Apple and stock components and are not distributed with the source.

## How each subsystem is implemented

| Subsystem | Reference | Implementation | Code |
| --- | --- | --- | --- |
| CPU, memory and thermal | macOS: XNU, `IOPlatformExpert`; Linux: `scmi-cpufreq`, `tsens-v2`, `qcom-spmi-adc5-gen3` | All eight CPU cores enabled; usable memory follows the target memory map, about 14.8 GiB on the 16 GB model (read from this tablet before building); Sm8750Thermal reads hardware temperatures, scales frequency with load and keeps thermal protection | `kernel/`, `boot/darwin/`, `drivers/soc/thermal/` |
| System root volume | macOS: `IOBlockStorageDevice`; Linux: `ufs-qcom` | macOS is read from internal UFS storage | `drivers/soc/ufs/`, `drivers/common/ramblock/` |
| Display and graphics | macOS: Metal; Linux: `drm/msm`, Turnip | Rendered by the Adreno 830 GPU (Turnip, with persistent `ir3` disk shader cache and prebuilt builtin shader packs) with native 4-LM DPU zero-copy flips, `DMA4+DMA5` hardware cursor plane and neutral PCC color matrix; measured panel scan rate about 119.876 Hz (not an application frame-rate claim) | `drivers/soc/gpu/`, `drivers/soc/display/`, `userland/turnip/`, `userland/metal/` |
| Applications | macOS: XNU, AppKit | Command-line programs and AppKit graphical apps, including ad-hoc signed applications | `kernel/`, `image/` |
| Touchscreen | macOS: `IOHIDDevice`; Linux: `nt36536` | Controller initialization, firmware communication, native multi-touch HID input and the automatic `erhai-osk` on-screen keyboard | `drivers/board/erhai/touch/`, `userland/osk/` |
| Active pen | macOS: `IOHIDDevice`; Linux: `nt36536` | HID pen input, pressure, tilt and scan controls | `drivers/board/erhai/touch/`, `userland/stylus/` |
| Keyboard cover | macOS: `IOHIDDevice`; Linux: `oneplus-pogo-keyboard`, `hid-magicmouse` | Keyboard, media keys, Caps state synchronization and sleep quiescing; the cover MCU's touchpad switch is turned on at each control session; a separate HID child delivers five absolute slots and mechanical clicks in MT2 USB format through AppleMultitouchTrackpadHIDEventDriver and AppleMultitouchDevice to WindowServer for gesture recognition | `drivers/board/erhai/keyboard/` |
| Wi‑Fi | macOS: CoreWLAN; Linux: `ath12k` | Sm8750Wifi, WCN7860 firmware, supplicant, desktop toggle and CoreWLAN join program; 5 GHz WPA2, association through the system interface, DHCP, DNS and HTTPS access | `drivers/soc/wifi/`, `userland/wifi-services/` |
| Bluetooth | macOS: `IOBluetooth`; Linux: `hci_qca` | WCN7860 firmware loaded from the stock `bluetooth_a` partition, connected through an in-kernel POSIX H4 UART compatibility shim to stock `BlueTool` and `bluetoothd` (Classic and BLE discovery, pairing and A2DP audio transport) | `drivers/soc/bluetooth/`, `userland/bt-probe/` |
| Sound | macOS: CoreAudio; Linux: `qdsp6`, `aw88261`, `wcd939x` | Native system audio output, six AW88261 amplifiers; ADSP firmware loaded read-only from the active slot's stock `modem_a`/`modem_b` partition; WCD9390 dual microphones with 48 kHz stereo recording | `drivers/soc/adsp/`, `drivers/soc/audio/`, `drivers/soc/audio-output/`, `drivers/soc/audio-input/` |
| Battery and charging | macOS: `IOPMPowerSource`; Linux: `qcom_battmgr`, `sc8547a` | System battery level, external power connection and net charging/discharging state; a charging path chosen by source: the stock SUPERVOOC charger and PPS charge directly through the two SC8547A charge pumps, standard PD and QC at a fixed 9 V, back to 5 V with a backoff when a path fails; cell supervision: full and recharge detection, charge voltage and current by temperature, over-voltage stop; the System Settings charge limit, served by an AppleSMC endpoint in `ErhaiPower` (the `CHLS` key only): charging stops at the limit while the source powers the system, and resumes 5 % below it; the system stays awake while it charges | `drivers/soc/power/`, `drivers/soc/adsp/` |
| Backlight | Linux: `ktz8866` | System brightness control, synchronized dual backlights (two KTZ8868) and display off/on | `drivers/board/erhai/backlight/` |
| Sensors (auto-brightness and auto-rotation) | macOS: `IOHIDEventService` | Ambient-light sensor exposed as a native HID event service to CoreBrightness for automatic brightness; accelerometer-driven four-edge screen rotation with synchronized touch coordinate mapping | `drivers/soc/sensors/`, `drivers/soc/adsp/` |
| Sleep and wake | macOS: `IOPMrootDomain`; Linux: `pm8941-pwrkey` | `s2idle` deep sleep (core power domain off) with power-key wake, hall-lid screen-off and automatic Wi‑Fi rejoin; wakes scheduled by the system do not fire yet | `kernel/`, `drivers/board/erhai/input/`, `drivers/soc/power/` |
| USB-C | macOS: `IOUSBHostFamily`; Linux: `ucsi_glink`, `dwc3` | Type-C UCSI role notifications and xHCI host controller loan/return switching; CDC-NCM networking and kernel logs are on by default, while the USB root shell, input injection and `erhai-bt-probe` require `--development`, see [Security](../SECURITY.en.md) | `drivers/soc/usb/`, `drivers/soc/power/`, `userland/usb-shell/` |
| Video codecs | macOS: VideoToolbox; Linux: `qcom/iris` | Iris VPU 3.5 driver attached to VideoToolbox by default: hardware decode for H.264, HEVC (8/10-bit), VP9 and AV1 plus hardware encode for H.264 and HEVC (8/10-bit); Chrome 158 or earlier decodes in software; `sm8750-video-vt=0` returns to software decoding throughout | `drivers/soc/video/`, `userland/video-service/` |
| External displays | Linux: `drm/msm/dp`, `phy-qcom-qmp-combo` | USB-C port state is available; actual DP link training and external scanout remain unimplemented | `drivers/soc/dp/` |
| Cameras | macOS: CoreMediaIO, AVFoundation; Linux: `qcom/camss`, `sc1300cs`, `sc820cs` | The front camera is registered as a system camera through a CoreMediaIO extension (`ErhaiCameraExtension`) that any app can use, at 30 fps with 50/60 Hz anti-banding; fixed-focus front/rear PNG capture through `ErhaiCamera.app` / `erhai-camera`; the rear camera is not in the system and there is no autofocus | `drivers/soc/camera/`, `userland/camera/`, `userland/camera-extension/` |
| Torch | Linux: `leds-qcom-flash` | First rear LED pair lit steady at its rated 500 mA (second LED pair is open on this board), derated by the module temperature at turn-on; controlled with `erhai-torch` | `drivers/soc/torch/`, `userland/torch/` |

## Where the names come from

The OnePlus Pad 2 Pro's codename is `erhai`: SM8750 / Adreno 830 SoC-common drivers use the `Sm8750` / `sm8750-` (or `Adreno830`) prefix, while board modules, firmware loaders and userland utilities specific to this tablet use `Erhai` / `erhai-` (or `Ufs*`).

Earlier versions drew on the Xiaomi Pad 8 Pro port [UniXNU-xiaomipad8pro](https://github.com/lenzhang/UniXNU-xiaomipad8pro) (codename `piano`, also SM8750). With all drivers now maintained directly in-tree, every kext, boot argument, sysctl, USB debug string and Metal cache path has converged on `Sm8750*`/`Erhai*` and legacy `Piano*` identifiers have been retired; upstream provenance and licences are recorded in [NOTICE](../NOTICE).

### Layered naming standard

- **SoC-common code**: all SM8750 / Adreno 830 directories, classes, bundles, sysctls and boot arguments use `Sm8750*` / `Adreno830*` (`sm8750_*` / `adreno830_*`, `sm8750-*`).
- **Board modules, firmware loaders and userland**: all OnePlus Pad 2 Pro board drivers, firmware loaders and CLI/GUI tools use `Erhai*` / `erhai-*` / `Ufs*`.
- **Stock macOS interfaces**: IOKit personalities, service properties and system class names matched by stock macOS components (such as `AppleSmartBattery`) stay unchanged.
- **No legacy prefixes**: zero `Piano*` / `piano-*` code identifiers are permitted in in-tree source files, kernel patches, boot arguments or build scripts.
