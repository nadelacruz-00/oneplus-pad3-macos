<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
<div align="center">

# Native macOS on the OnePlus Pad 3 (OPD2415)

**An unofficial port of [yzddmr6/onepluspad-2pro-macos](https://github.com/yzddmr6/onepluspad-2pro-macos) to the OnePlus Pad 3**

[Status](#status) · [Findings](#findings) · [Before you start](#before-you-start) · [Step by step](#step-by-step) · [Updating](#updating-macos) · [Recovery](#if-something-goes-wrong) · [Credits](#credits)

</div>

> [!CAUTION]
> **Experimental. Installing erases the tablet and rewrites its slot A boot chain.** A mistake can leave a tablet that only EDL (Qualcomm emergency download) can recover. This page records what was done on one tablet. Check every value against your own device, and do not start unless you could recover it over EDL.

macOS 27.3 (the upstream 0.6.3 release) runs natively on a OnePlus Pad 3, next to Ubuntu, both started from the UniXNU boot menu. Almost everything is upstream's work for the Pad 2 Pro (OPD2413). The two tablets share the board ("erhai", Snapdragon 8 Elite SM8750), panel, touch controller, keyboard cover and 512 GB disk. This fork adds what the Pad 3 needs, records what was measured on it, and documents how the lab tablet was brought there.

Please report problems with this port in this repository, not upstream. Upstream's own README (feature list, FAQ, how it works) is in [UPSTREAM-README.md](UPSTREAM-README.md).

## Status

Measured on the lab tablet (OPD2415, 512 GB, 16 GB RAM) with macOS port 0.6.3, on 2026-12-08.

| | Feature | Result on the OnePlus Pad 3 |
| :---: | --- | --- |
| ✅ | Install | Installed with `tools/install` in the `linux-macos` layout (macOS + Ubuntu) |
| ✅ | Boot | Stage 0 → UniXNU menu → macOS or Ubuntu |
| ✅ | Display | 3392×2400 at 120 Hz (vblank measured at 8.33 ms), HiDPI scales |
| ✅ | Touchscreen, keyboard cover, trackpad | Work as on the Pad 2 Pro |
| ✅ | Wi‑Fi | Works, using the OPD2415's own `bdwlan.elf` |
| ✅ | Bluetooth | Works (WCN7860, firmware `BTFW.GANGES`) |
| ✅ | Charging | Charges through the buck charger. Fast charging (SUPERVOOC/PPS) is deliberately off; see [Findings](#charging) |
| ✅ | In-place updates | `tools/install update` took the tablet from 0.6.1 to 0.6.3 without touching the system volume or data |
| ✅ | Ubuntu dual boot | Ubuntu (TheMojoMan's erhai kernel) boots from the UniXNU menu after the install |
| 🟡 | Window dragging | About 40 fps rather than 120 while dragging windows; the cursor and light redraws run at 120 Hz. See [Findings](#display-and-gpu) |
| ❌ | Stylus (OnePlus Stylo 2) | No pen input under macOS. The same pen works under Ubuntu. See [Findings](#stylus) |
| ❌ | Stylus charging | Not supported under macOS (as upstream) |

Everything else (audio, sensors, sleep, cameras, video decoding) is upstream's work and is expected to behave as in the [upstream status table](UPSTREAM-README.md#status). It has not been checked item by item on the Pad 3.

## Findings

### What differs from the Pad 2 Pro

| Item | OPD2413 (upstream) | OPD2415 (this port) | How it was found |
|---|---|---|---|
| `oplusboot.prjname` | 24926 | **24976** | Read on the device (Gate A) |
| GPT `super` last LBA | 3617585 | **3228633** | `OPD2415_EDL.zip:IMAGES/rawprogram0.xml` |
| `userdata` first LBA | 3617586 | **3228634** | same |
| Wi‑Fi `bdwlan.elf` | OPD2413 build | **OPD2415 16.0.1.302 (EX01) `odm.img`** | OTA comparison |
| LUN0 GPT types of `vbmeta_system` / `vbmeta_vendor` with slot A active | upstream values | **reversed** (`FE3AB853-…` on the active slot) | GPT dumps before and after `--set-active=a` |
| RTC offset in SDAM | n/a | `0xbc` (shared by macOS and Ubuntu) | `boards/erhai/board.toml [rtc]` |

The rest of the pinned stock firmware is identical or only build drift. `gen80000_zap.mbn` differs only in its OEM signature. The full list with the charging work and ADSP firmware handling is in [PORT-OPD2415.md](PORT-OPD2415.md).

### Display and GPU

- The panel runs at a real **120 Hz**: the display driver's vblank interval is 8.33 ms. A cursor-only trace delivers frames every 8.34 ms (p50).
- **Dragging a window runs at about 40 fps** (one new frame every 25 ms, three vblanks). Each frame takes about **20 ms of GPU render time** (p50 19.8 ms) with the GPU at 80 % busy.
- The GPU already runs at its **fused maximum of 1100 MHz** (speed bin 2, `speed-bin 0xe8`). No power profile or thermal limit caps it, so there is no clock headroom to unlock.
- The cost does **not** scale with pixels: at the 225 % scale (21 % fewer pixels) render time is still 19.9 ms. Reduce Transparency, a still wallpaper and quitting other apps do not help either. It is a fixed per-frame cost in the Metal-on-Adreno path, probably the same on the Pad 2 Pro.
- Leads for a fix, best first: the GPU's LLCC system-cache slices (only one slice is activated under macOS), SMMU stalls in the paged GPU memory mode, and a fixed extra pass or cross-queue wait per frame.

### Stylus

- The pen is not a Bluetooth device for drawing. The NT36536 touch controller detects it, and the driver publishes it as "NT36536 Active Pen" (`ErhaiStylusHID`).
- On the Pad 3, `erhai-pen on` turns pen scanning on without error (`ErhaiPenScan = Yes`, `ErhaiPenScanError = No`). But the controller sends **no pen reports at all**: no input and no driver log lines while writing.
- The pen was fully charged and worked under Ubuntu on the same tablet hours earlier, so the fault is on the macOS side. The driver sends the Pad 2 Pro's pen-scan command (`0x107f`/`0x117f` to register `0x130950`). The Pad 3 and Stylo 2 probably need a different command or pen-protocol setting. The next step is comparing with the NT36536 pen setup in the working Linux driver.

### Charging

`[power] stock_variant` for OPD2415 ships as `"unknown"`. That keeps both charge pumps off: no SUPERVOOC and no PPS. The buck charger still charges. Fast charging stays off until the battery gauge variant and its qualification are confirmed on the tablet. The details and the stock limits that would apply are in [PORT-OPD2415.md](PORT-OPD2415.md#charging-limits).

### Installer fix

Over WSL2 and usbipd, the RAM installer's USB serial port can appear before the tablet's shell reads it, so the first command after a RAM boot was lost and the install stopped with `Serial response timed out`. `wait_ram_session` now probes with `echo ready` until the shell answers.

### How to measure it yourself

The diagnostic commands (frame traces, GPU clock, pen and Bluetooth state) are in [docs/OPD2415-DIAGNOSTICS.md](docs/OPD2415-DIAGNOSTICS.md).

## Before you start

**Never install OxygenOS 16.0.3.500 or later.** It raises the anti-rollback index. **Never use `fastboot --slot all`.**

You need:

| What | Details |
|---|---|
| Tablet | OnePlus Pad 3 (OPD2415), 512 GB, **bootloader unlocked**, and `fastboot flashing unlock_critical` done. The lab tablet ran OxygenOS 16.0.1.302 (EX01) |
| Battery | 80 % or more for the install |
| Computer | Linux, or Windows 11 with WSL2 (the lab setup). For the build: x86-64 with Docker and KVM, about 200 GB free, 32 GB RAM recommended |
| Apple files | iPhoneOS SDK from Xcode 26.5, macOS SDK from Xcode 26.1, Kernel Debug Kit 26.5.2 (Apple Developer sign-in required); see [build inputs](docs/BUILD.en.md#inputs) |
| USB | A USB-C data cable. On WSL2: [usbipd-win](https://github.com/dorssel/usbipd-win) |
| Backup disk | An external SSD large enough for raw partition dumps plus your Ubuntu `/home` |
| Stock firmware | The full OTA zip of the build your tablet runs, with its MD5 checked |

Commands below use `<SN>` for your tablet's fastboot serial (`fastboot devices`) and `<bundle>` for the built bundle directory. **Every step marked ⚠️ writes to the tablet.** Everything else is read-only or runs on the computer.

## Step by step

The full lab procedure, with every check and the reason for it, is in [docs/OPD2415-PORT.en.md](docs/OPD2415-PORT.en.md). These steps follow it in order.

### 1. Set up the computer

```sh
git clone https://github.com/nadelacruz-00/oneplus-pad3-macos.git
cd oneplus-pad3-macos
sudo install -m 644 tools/installer/70-onepluspad-2pro-macos-installer.rules /etc/udev/rules.d/
sudo udevadm control --reload
```

On WSL2, bind the tablet once in an administrator PowerShell, then attach it whenever it changes mode (fastboot, RAM installer):

```powershell
usbipd list
usbipd bind --busid <BUSID>
usbipd attach --wsl --auto-attach --busid <BUSID>
```

Put the tablet in **bootloader fastboot**: hold Volume Down + Power from off, or run `sudo reboot bootloader` in Ubuntu. Check that `fastboot devices` lists it.

### 2. Back everything up

Before any write, from Linux on the tablet (read-only) and onto the external SSD, then copy to the computer and verify:

1. A raw dump of every partition of both slots, plus `sgdisk --backup` of every LUN (`sda` to `sdf`), with a `SHA256SUMS` file.
2. The full OTA zip of the running firmware.
3. If you have Ubuntu: a file-level backup of it, as in [UBUNTU-BACKUP.md](tools/opd2415/ubuntu-migrate/UBUNTU-BACKUP.md).

### 3. Build the bundle

Put the Apple files in an inputs directory as [BUILD.en.md](docs/BUILD.en.md#inputs) describes. With the tablet in fastboot (the build boots it once from RAM to read its memory map, and writes nothing):

```sh
tools/build bundle --inputs /path/to/inputs --output /path/to/build --layout linux-macos --serial <SN>
```

The bundle lands in `/path/to/build/bundle-linux-macos`. The first build takes about an hour or more; later builds reuse the inputs and caches (about 30 minutes for 0.6.3). Use `--layout macos` if you don't want Ubuntu.

### 4. Make slot A match slot B ⚠️

The installer works only on **active slot A**. On the lab tablet, slot A held older firmware than slot B, so 30 partitions of slot A were made byte-identical to slot B:
- 15 with `fastboot flash <p>_a`, each image zero-padded to the full partition size;
- 15 critical ones (xbl, tz, abl and others, which ABL refuses to flash) copied with [tools/opd2415/ram-copy-a.py](tools/opd2415/ram-copy-a.py) inside the RAM installer, first with `--dry-run`.

Follow [Slot A alignment](docs/OPD2415-PORT.en.md#slot-a-alignment) exactly. Skip this step only if every slot A partition already matches slot B.

### 5. Switch to slot A ⚠️

1. Keep the slot A boot triplet (`boot_a.img`, `init_boot_a.img`, `vendor_boot_a.img`) from your dumps in one folder, the `--android-backup` folder.
2. Park the RAM installer in `boot_a`, so that a stray boot of slot A can't start Android on the wrong metadata:
   ```sh
   fastboot -s <SN> flash boot_a <bundle>/installer.img
   ```
3. Switch, and always go back to the bootloader (never a plain reboot here):
   ```sh
   fastboot -s <SN> --set-active=a
   fastboot -s <SN> reboot bootloader
   fastboot -s <SN> getvar current-slot          # must print a
   fastboot -s <SN> getvar slot-retry-count:a
   ```

Each normal boot of slot A before the install uses up one retry (7 at most). Keep normal reboots to a minimum; see [Boot path and retry count](docs/OPD2415-PORT.en.md#boot-path-and-retry-count).

### 6. Pass the three gates (read-only)

| Gate | Command | Passes when |
|---|---|---|
| A | `python3 tools/install inspect --serial <SN> --bundle <bundle> --lab-inspect-current-gpt` | Model check passes and `oplusboot.prjname=24976` is read |
| B | `fastboot -s <SN> boot <build>/boot.img` (diagnostic image) | XNU runs about 300 s and resets itself; hold Volume Down so it lands in fastboot |
| C | `python3 tools/install install --serial <SN> --bundle <bundle> --layout linux-macos --work <new dir> --lab-replace-foreign-gpt --android-backup <dir>` | Only `PLAN` lines, then `Returned to fastboot without issuing storage write commands` |

`--lab-replace-foreign-gpt` accepts only the exact Ubuntu dual-boot GPT recorded for the lab tablet (`LAB_FOREIGN_GPT` in `tools/installer/layout.py`). **On another tablet, read your GPT read-only and update that constant and its test first.** Likewise check LUN0 entries 6–9 against the pins in `boards/erhai/board.toml`.

### 7. Prepare Ubuntu to survive the install (optional) ⚠️

The install deletes the old Ubuntu partitions. To bring Ubuntu back afterwards under the UniXNU menu, prepare it first with the `erhai-migrate` kit in [tools/opd2415/ubuntu-migrate/](tools/opd2415/ubuntu-migrate/README.md):
1. `sudo python3 ./erhai-migrate check` must say `READY to apply`.
2. Install a kernel with `CONFIG_GUNYAH_WATCHDOG=y`. Without it, Ubuntu resets about 32 s after every UniXNU boot.
3. Run `sudo python3 ./erhai-migrate apply`, do the rehearsal boot, and check `verify-sdam`.
4. Take the final backup (`rootfs.tar.zst`, `home.tar.zst`, `esp.img`, `SHA256SUMS`) and verify a second copy on the computer.

Details are in [Ubuntu migration and backup](docs/OPD2415-PORT.en.md#ubuntu-migration-and-backup). To reach Ubuntu before the install without using a slot A retry: `sudo reboot bootloader` in Ubuntu, then `fastboot -s <SN> boot boot_b.img`.

### 8. Install ⚠️

Slot A active, bootloader fastboot, battery at 80 % or more, Gate C passed on this exact bundle:

```sh
python3 tools/install install --serial <SN> --bundle <bundle> --layout linux-macos \
  --work <new private dir> --lab-replace-foreign-gpt \
  --android-backup <dir with boot_a.img, init_boot_a.img, vendor_boot_a.img> --erase-android
```

It backs up the GPT and boot triplet to `--work/backup/`, writes the new partition table, flashes the macOS partitions, trial-boots from RAM, and flashes `boot_a` last. Over usbipd most of the time is `macos_root` (about 28 minutes); `macos_data` then sits silent for about 5 minutes while the bootloader erases it.

**If it stops midway**, keep the `--work` folder and go back to fastboot. Then run `resume`, first without and then with `--erase-android`:

```sh
python3 tools/install resume --serial <SN> --bundle <bundle> --work <same dir>
python3 tools/install resume --serial <SN> --bundle <bundle> --work <same dir> --erase-android
```

Then `fastboot -s <SN> reboot`. Pick **macOS** in the UniXNU menu; hold a volume key at power-on to show it.

### 9. Restore Ubuntu (optional) ⚠️

After the install, `linux_rootfs` and `linux_data` are empty. The fast route:

1. On the computer, build the root image from your backup, without root (it needs e2fsprogs 1.47.1+ with libarchive):
   ```sh
   tools/opd2415/build-ubuntu-images.sh <verified backup dir> <out>
   img2simg -s <out>/linux_rootfs.img <out>/linux_rootfs.simg
   ```
2. Flash only the root file system (about 20 minutes over usbipd):
   ```sh
   fastboot -s <SN> erase linux_rootfs
   fastboot -s <SN> -S 256M flash linux_rootfs <out>/linux_rootfs.simg
   fastboot -s <SN> reboot
   ```
3. Pick **Ubuntu** in the UniXNU menu. At the login screen press **Ctrl+Alt+F3** and log in on the text console. Don't start the desktop: `/home` is still empty.
4. Plug in the backup SSD, mount it, and restore `/home` with [restore-home-on-tablet.sh](tools/opd2415/restore-home-on-tablet.sh). Run it once read-only to check, then with `--format`:
   ```sh
   lsblk -o NAME,SIZE,FSTYPE,LABEL
   sudo mkdir -p /mnt/ssd && sudo mount /dev/sdX1 /mnt/ssd
   sudo bash restore-home-on-tablet.sh /mnt/ssd/<backup folder>
   sudo bash restore-home-on-tablet.sh /mnt/ssd/<backup folder> --format
   sudo reboot
   ```
5. In Ubuntu, check that `findmnt / /home` shows `linux_rootfs` and `linux_data`, and that `sudo erhai-uefi status` is OK.

### 10. Check macOS

In macOS Terminal:
```sh
sysctl -a | grep -i piano_bt        # Bluetooth firmware loaded
erhai-bench modes                   # 120 Hz modes listed
```
Switch between systems from the UniXNU menu, the macOS menu bar app, or `boot-switch` in Ubuntu.

## Updating macOS

Updates replace only the boot files on the ESP: no reinstall, and your files stay. Rebuild the bundle from the new source (step 3), put the tablet in fastboot, then:

```sh
python3 tools/install update --serial <SN> --bundle <new bundle> --work <dir>            # read-only plan
python3 tools/install update --serial <SN> --bundle <new bundle> --work <dir> --execute  # writes the ESP ⚠️
```

The plan refuses if the new bundle needs a full reinstall (a different system volume or memory map). The previous kernel is kept as `BOOT.PREV.BIN`, and the boot menu falls back to it if the new one fails to boot. 0.6.1 → 0.6.3 changed only `BOOT.BIN` and took under 5 minutes.

## If something goes wrong

- **Back to fastboot:** hold Volume Down + Power, or pick `Fastboot`, the last entry in the UniXNU menu.
- **Install stopped midway:** see `resume` in [step 8](#8-install-). Keep the `--work` folder.
- **Slot A retries running low:** read `slot-retry-count:a` in fastboot before normal boots, and stop at 3 or less ([details](docs/OPD2415-PORT.en.md#boot-path-and-retry-count)).
- **A new Ubuntu kernel doesn't boot:** run `sudo /usr/lib/erhai-migrate/erhai-uefi rollback` from a working Ubuntu.
- **General recovery** (restoring Android, the GPT backup): see [installation](docs/INSTALL.en.md#installation-stopped-midway).
- **Last resort:** EDL with the stock firmware package for your build.

## Repository layout for this port

| Path | What it is |
|---|---|
| [PORT-OPD2415.md](PORT-OPD2415.md) | Board differences, bring-up gates, ADSP firmware slot, charging limits |
| [docs/OPD2415-PORT.en.md](docs/OPD2415-PORT.en.md) | The full lab procedure with every check |
| [docs/OPD2415-DIAGNOSTICS.md](docs/OPD2415-DIAGNOSTICS.md) | Commands and measured results for display, GPU, stylus and Bluetooth |
| [tools/opd2415/](tools/opd2415/) | Slot alignment, Ubuntu migration kit, image build and `/home` restore scripts |
| [UPSTREAM-README.md](UPSTREAM-README.md) | Upstream's README for the Pad 2 Pro |

## Credits

The macOS port itself is the work of **[yzddmr6](https://github.com/yzddmr6)** and the upstream contributors, whose full history is kept in this repository: [bigshezhang](https://github.com/bigshezhang), [EnglandLobster](https://github.com/EnglandLobster), leozhang, [xtyxtyx](https://github.com/xtyxtyx), [Jack4A](https://github.com/Jack4A), [linux0922](https://github.com/linux0922) and [wuyi-levard](https://github.com/wuyi-levard). Please consider [sponsoring upstream](SPONSORS.md).

The OPD2415 changes are by [nadelacruz-00](https://github.com/nadelacruz-00), with help from Claude (Anthropic). The Ubuntu side of the dual boot uses TheMojoMan's erhai kernel.

## License and disclaimer

Licensing is unchanged from upstream: see [NOTICE](NOTICE) and [LICENSES/](LICENSES/). Apple files are not distributed: you build the bundle yourself. Bundled stock firmware, including the OPD2415 `bdwlan.elf`, carries a provenance label only and grants no rights. This project is not affiliated with Apple, Qualcomm, OnePlus or the upstream project. You use it at your own risk; read [upstream's disclaimer](UPSTREAM-README.md#disclaimer).
