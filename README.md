<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
<div align="center">

# Native macOS on the OnePlus Pad 3 (OPD2415)

**An unofficial port of [yzddmr6/onepluspad-2pro-macos](https://github.com/yzddmr6/onepluspad-2pro-macos) to the OnePlus Pad 3**

[Status](#status) · [Findings](#findings) · [Before you start](#before-you-start) · [Step by step](#step-by-step) · [Updating](#update-macos) · [Recovery](#if-a-problem-occurs) · [Agent guide](docs/OPD2415-AGENT-INSTALL.md) · [Credits](#credits)

</div>

> [!CAUTION]
> **This port is experimental. The install erases the tablet and writes the slot A boot chain.** An error can make the tablet unbootable. Then only EDL (Qualcomm emergency download) can recover it. This page records the procedure on one tablet. Compare each value with your own tablet. Do not start if you cannot recover the tablet with EDL.

macOS 27.3 runs natively on a OnePlus Pad 3. The macOS port version is 0.12.3, the upstream release, with one fix for the detached keyboard cover (upstream PR #390). Ubuntu runs on the same tablet. The UniXNU boot menu starts each system.

Upstream wrote almost all of the port for the Pad 2 Pro (OPD2413). The two tablets use the same board ("erhai", Snapdragon 8 Elite SM8750). They also use the same panel, touch controller, keyboard cover and 512 GB disk. This fork adds the changes that the Pad 3 needs. It also records the measurements on the Pad 3 and the procedure for the lab tablet.

Report problems with this port in this repository, not upstream. The upstream README has the feature list, the FAQ and the design description. It is in [UPSTREAM-README.md](UPSTREAM-README.md).

## Status

These results are from the lab tablet: OPD2415, 512 GB, 16 GB RAM, macOS port 0.12.3, 2026-12-18.

| | Feature | Result on the OnePlus Pad 3 |
| :---: | --- | --- |
| ✅ | Install | `tools/install` installed macOS with the `linux-macos` layout (macOS and Ubuntu) |
| ✅ | Boot | Stage 0, then the UniXNU menu, then macOS or Ubuntu |
| ✅ | Screen | 3392×2400 at 120 Hz. The measured vblank interval is 8.33 ms. HiDPI scales operate |
| ✅ | Touchscreen, keyboard cover, trackpad | Operate as on the Pad 2 Pro when the keyboard cover is attached |
| ✅ | Keyboard cover, detached | Typing operates over Bluetooth LE, with the same Mac key layout as the attached cover: the magnifier key is fn, Command is next to the space bar, and Esc is Escape (upstream PR #390, user test 2026-12-18). You must pair the keyboard one time. Refer to [Keyboard cover over Bluetooth](#keyboard-cover-over-bluetooth) |
| ✅ | Trackpad, detached | Operates over Bluetooth LE as a native trackpad, with gestures and press to click. Upstream added this in 0.12.1 (upstream issue #287) |
| ✅ | Wi‑Fi | Operates with the OPD2415 `bdwlan.elf` file. Measured 188 Mbit/s down and 182 Mbit/s up. WPA3 and enterprise Wi‑Fi are in the port. Nobody tested them on the Pad 3 |
| ✅ | Bluetooth | Operates (WCN7860, firmware `BTFW.GANGES`) |
| ✅ | AirDrop | Operates in the two directions with an iPhone, **only when no Apple ID is signed in**. Refer to [AirDrop and the Apple ID](#airdrop-and-the-apple-id) |
| ✅ | Front camera | Operates in Photo Booth as "Front Camera" |
| ✅ | Video | YouTube in Safari plays smoothly with hardware decoding |
| ✅ | Memory | Swap is encrypted (`vm.swapusage` shows `(encrypted)`). Nobody did a memory stress test on the Pad 3 |
| ✅ | Charging | The buck charger charges the battery. Fast charging (SUPERVOOC and PPS) is off on purpose. Refer to [Charging](#charging) |
| ✅ | Stylus charging | The CPS8601 charger charges an attached OnePlus Stylo 2. The OPD2415 stock dtbo has the same charger settings as the Pad 2 Pro |
| ✅ | Stylus input (OnePlus Stylo 2) | Operates on 0.12.0. On 0.10.2 the pen gave no input. Version 0.10.3 added more NT36536 pen types (upstream PR #242). Refer to [Stylus](#stylus) |
| ✅ | Window drag and general use | Smooth on 0.12.0. Window drags of System Settings and Finder are smooth, and almost all daily use is smooth (user report, 2026-12-17, not a frame trace). Version 0.10.3 merges all ready frames into each refresh and replaces PR #269, which this port used with 0.10.2 |
| ✅ | Ghostty and other apps | Version 0.11.1 stops the random crash at app launch (upstream issue #271). Ghostty opens from the Dock with no crash, and no launcher script is necessary |
| ✅ | Update | `tools/install update` changed the tablet from 0.6.1 to 0.6.3, 0.7.1 and 0.7.3 (ESP and `boot_a`), and from 0.10.1 to 0.10.2, from 0.10.2 to 0.12.0, from 0.12.0 to 0.12.2 and from 0.12.2 to 0.12.3 (ESP only). It did not change the system volume or the user data. From 0.7.x to 0.8 or later, only a macOS reinstall is possible. Refer to [From 0.7.x to 0.8 or later](#from-07x-to-08-or-later) |
| ✅ | Slot health | Slot A is marked successful, and `boot_b` is a copy of `boot_a`. Refer to [step 11](#11-mark-slot-a-successful-) |
| ✅ | Ubuntu dual boot | Ubuntu (TheMojoMan's erhai kernel) starts from the UniXNU menu after the install |

The other features come from upstream: audio, sensors, sleep and the battery charge limit. They probably operate as in the [upstream status table](UPSTREAM-README.md#status). Nobody tested them one by one on the Pad 3.

## Findings

### Differences from the Pad 2 Pro

| Item | OPD2413 (upstream) | OPD2415 (this port) | Source |
|---|---|---|---|
| `oplusboot.prjname` | 24926 | **24976** | Read on the tablet (Gate A) |
| GPT `super` last LBA | 3617585 | **3228633** | `OPD2415_EDL.zip:IMAGES/rawprogram0.xml` |
| `userdata` first LBA | 3617586 | **3228634** | Same file |
| Wi‑Fi `bdwlan.elf` | OPD2413 build | **OPD2415 16.0.1.302 (EX01) `odm.img`** | OTA comparison |
| LUN0 GPT types of `vbmeta_system` and `vbmeta_vendor`, slot A active | Upstream values | **Opposite** (`FE3AB853-…` on the active slot) | GPT dumps before and after `--set-active=a` |
| RTC offset in SDAM | Not applicable | `0xbc`. macOS and Ubuntu use the same offset | `boards/erhai/board.toml [rtc]` |

The other stock firmware files in the build are the same, or they have only small build differences. `gen80000_zap.mbn` has a different OEM signature only. [PORT-OPD2415.md](PORT-OPD2415.md) has the full list, the charging work and the ADSP firmware procedure.

### Screen and GPU

- **Update, 0.12.0 (2026-12-17):** upstream 0.10.3 fixed the frame order in a different way, and upstream closed PR #269. This port now uses the upstream fix. On 0.12.0, window drags of System Settings and Finder are smooth, and almost all daily use is smooth (user report, not a frame trace). The measurements below are history: from 0.10.2 with PR #269, and from 0.7.1. Do a new frame trace on 0.12.0 to replace them.
- **Update, 0.10.2 (2026-12-15):** a trackpad drag of the System Settings window gives approximately 108 flips per second, with 0 underruns. The measurements below are from 0.7.1. Version 0.10.2 wakes the GPU at input and changes the CPU and GPU frequency rules.
- With the 0.10.2 hardware cursor and without PR #269, the display showed 9 of 425 frames out of swap order in a 15 s trace (up to 3 frames back). The result was torn blocks and flicker. PR #269 sorts the swap queue. After it, a 15 s trace with a Settings drag, typing and a click shows 1 of 1611 frames out of order (0.06 %), 3.9 % long frames (53 % before), a frame interval p95 of 16.6 ms (108 ms before) and WindowServer at 11 to 46 % CPU during the drag (90 to 200 % before). Each swap waits longer before the display programs it (p50 6.7 ms), because the queue keeps the order.
- The panel operates at **120 Hz**. The screen driver measures a vblank interval of 8.33 ms.
- In a trace with cursor movement only, the frame interval is 8.34 ms (p50).
- **A window drag gives approximately 40 fps.** The frame interval is 25 ms, which is three vblanks.
- Each drag frame uses approximately **20 ms of GPU time** (p50 19.8 ms). The GPU is busy 80 % of the time.
- The GPU operates at its **fused maximum of 1100 MHz** (speed bin 2, `speed-bin 0xe8`). No power profile or thermal limit decreases the clock. Thus a higher clock is not available.
- The GPU time does **not** change with the pixel count. At the 225 % scale, the image has 21 % fewer pixels, but the GPU time is 19.9 ms.
- "Reduce Transparency", a still wallpaper and fewer open apps do not decrease the GPU time.
- Thus each frame has a fixed cost in the Metal-on-Adreno path. The Pad 2 Pro probably has the same cost.
- Possible causes, most probable first:
  1. macOS activates only one LLCC system-cache slice. The GPU slices are possibly not active.
  2. SMMU stalls in the paged GPU memory mode.
  3. A fixed extra pass, or a wait between GPU queues, in each frame.

### Stylus

- The pen does not use Bluetooth for input. The NT36536 touch controller senses the pen. The driver reports the pen as "NT36536 Active Pen" (`ErhaiStylusHID`).
- On the Pad 3, `erhai-pen on` starts pen scanning with no error. The driver reports `ErhaiPenScan = Yes` and `ErhaiPenScanError = No`.
- But the controller sends **no pen reports**. The pen moves no cursor and draws nothing. The driver writes no log lines.
- The pen had a full charge. It operated in Ubuntu on the same tablet some hours before. Thus the problem is in the macOS driver.
- The driver sends the pen-scan command of the Pad 2 Pro (`0x107f` and `0x117f` to register `0x130950`). The Pad 3 and the Stylo 2 possibly need a different command or pen protocol setting.
- Next step: compare the driver with the pen setup in the Linux NT36536 driver, which operates.
- These results are from 0.10.2. Version 0.10.3 added NT36536 pen types 1 to 6 (upstream PR #242). On 0.12.0 (2026-12-17), the pen operates on the Pad 3.
- Stylus charging operates since 0.11.0. The tablet charges an attached pen, and the pen stays connected over Bluetooth.

### AirDrop and the Apple ID

- AirDrop finds no device when an Apple ID is signed in. Sign out of the Apple ID, set AirDrop to "Everyone", and AirDrop operates in the two directions.
- Cause: with an Apple ID, `sharingd` uses the Apple ID path. That path needs an IDS registration for the tablet. Apple refuses IDS registration for this hardware: iMessage activation fails with `ServerRegistrationUnsupported`, and the `com.apple.private.alloy.nearby` account has no `fromURI` (`IDSIDQueryController` error -3000). FaceTime activation operates, but it does not help.
- The Wi‑Fi and Bluetooth parts operate in the two cases. The `awdl0` link and the BLE discovery have no errors.
- Thus you must select: the Apple ID (iCloud, Find My, FaceTime) or AirDrop. The software cannot change this, because Apple's servers refuse the registration.
- Version 0.12.0 removes the `DisableScanEnhancements` Bluetooth setting that 0.11.0 wrote. Upstream found that this setting stops Classic Bluetooth search and pairing. AirDrop operates without it. Do not write the setting again.

### Keyboard cover over Bluetooth

- The keyboard cover is the same as the Pad 2 Pro cover. It advertises as "OnePlus Pad 3 Keyboard", with the same Bluetooth LE vendor and product ID (`0x22D9`/`0x3869`), the same 567-byte HID report map and the same report IDs (1, 2 and 3).
- The keyboard does not appear in System Settings > Bluetooth. To pair it, scan with CoreBluetooth for all devices (`scanForPeripheralsWithServices:nil`). Then attach the keyboard to the tablet. After approximately 5 s, the keyboard advertises. Connect to it (`connectPeripheral:`), and macOS pairs it.
- After the pairing, the keys and the trackpad operate when the keyboard is detached. Upstream 0.12.1 added the detached trackpad (upstream issue #287).
- Up to 0.12.3, upstream sends the detached keys to macOS without the Mac key layout: the magnifier key is F23, Option is next to the space bar, and Esc is "Back". This port has the fix of upstream PR #390 (issue #389). Then the detached keys use the same layout as the attached cover: the magnifier key is fn (F keys, Page Up/Down, Home/End, forward delete), Command is next to the space bar, and Esc is Escape.
- If you swapped Alt and Command with `hidutil` or the Modifier Keys setting, remove that change. If you do not remove it, the keys are swapped two times.

### Charging

For OPD2415, `[power] stock_variant` has the value `"unknown"`. This value keeps the two charge pumps off. Thus SUPERVOOC and PPS do not operate. The buck charger continues to charge the battery.

Fast charging stays off until a person checks the battery gauge variant and its qualification on the tablet. [PORT-OPD2415.md](PORT-OPD2415.md#charging-limits) gives the details and the stock limits.

### Installer correction

With WSL2 and usbipd, the USB serial port of the RAM installer can appear before the tablet shell reads it. Then the tablet lost the first command, and the install stopped with `Serial response timed out`. Now `wait_ram_session` sends `echo ready` until the shell answers.

### Measurements

[docs/OPD2415-DIAGNOSTICS.md](docs/OPD2415-DIAGNOSTICS.md) gives the diagnostic commands and their results. It includes frame traces, GPU clock, pen state and Bluetooth state.

## Before you start

> [!WARNING]
> **Do not install OxygenOS 16.0.3.500 or a later version.** These versions increase the anti-rollback index.
>
> **Do not use `fastboot --slot all`.**

Get these items:

| Item | Requirement |
|---|---|
| Tablet | OnePlus Pad 3 (OPD2415), 512 GB. The bootloader must be unlocked. You must also run `fastboot flashing unlock_critical`. The lab tablet had OxygenOS 16.0.1.302 (EX01) |
| Battery | 80 % or more for the install |
| Computer | Linux, or Windows 11 with WSL2 (the lab used WSL2). For the build: x86-64 with Docker and KVM, approximately 200 GB of free space and 32 GB of RAM |
| Apple files | iPhoneOS SDK from Xcode 26.5, macOS SDK from Xcode 26.1 and Kernel Debug Kit 26.5.2. You must sign in to Apple Developer to get them. Refer to [build inputs](docs/BUILD.en.md#inputs) |
| USB | A USB-C data cable. On WSL2, also [usbipd-win](https://github.com/dorssel/usbipd-win) |
| Backup disk | An external SSD. It must hold raw dumps of all partitions and your Ubuntu `/home` |
| Stock firmware | The full OTA zip of the firmware version on your tablet. Check its MD5 |

In the commands, `<SN>` is the fastboot serial number of your tablet (`fastboot devices` shows it). `<bundle>` is the directory of the bundle that you build in step 3.

**⚠️ marks each step that writes to the tablet.** The other steps only read the tablet, or they operate on the computer only.

## Step by step

[docs/OPD2415-PORT.en.md](docs/OPD2415-PORT.en.md) gives the full lab procedure, with each check and its reason. These steps follow it in the same sequence.

### 1. Prepare the computer

1. Download the repository:
   ```sh
   git clone https://github.com/nadelacruz-00/oneplus-pad3-macos.git
   cd oneplus-pad3-macos
   ```
2. Install the udev rule:
   ```sh
   sudo install -m 644 tools/installer/70-onepluspad-2pro-macos-installer.rules /etc/udev/rules.d/
   sudo udevadm control --reload
   ```
3. On WSL2 only: open PowerShell as administrator. Bind the tablet one time:
   ```powershell
   usbipd list
   usbipd bind --busid <BUSID>
   ```
4. On WSL2 only: attach the tablet. The `--auto-attach` option attaches it again after each mode change:
   ```powershell
   usbipd attach --wsl --auto-attach --busid <BUSID>
   ```
5. Put the tablet in **bootloader fastboot**. Use one of these methods:
   - With the tablet off, hold Volume Down and Power.
   - In Ubuntu, run `sudo reboot bootloader`.
6. Run `fastboot devices`. Make sure that the list shows the tablet.

### 2. Make the backups

Make each backup before the first write. Do the dumps from Linux on the tablet, in read-only mode. Write them to the external SSD.

1. Make a raw dump of each partition of the two slots.
2. Run `sgdisk --backup` for each LUN (`sda` to `sdf`).
3. Make a `SHA256SUMS` file for the dumps.
4. Keep the full OTA zip of the firmware on the tablet.
5. If you use Ubuntu, make a file-level backup. Refer to [UBUNTU-BACKUP.md](tools/opd2415/ubuntu-migrate/UBUNTU-BACKUP.md).
6. Copy the backups to the computer. Check the copy with `sha256sum -c SHA256SUMS`.

### 3. Build the bundle

1. Put the Apple files in an inputs directory. Refer to [BUILD.en.md](docs/BUILD.en.md#inputs).
2. Put the tablet in fastboot.
3. Run the build:
   ```sh
   tools/build bundle --inputs /path/to/inputs --output /path/to/build --layout linux-macos --serial <SN>
   ```

The build starts the tablet from RAM one time to read its memory map. It does not write to the tablet. The bundle goes into `/path/to/build/bundle-linux-macos`.

The first build takes one hour or more. Later builds use the inputs and caches again. The 0.6.3 build took approximately 30 minutes. If you do not want Ubuntu, use `--layout macos`.

### 4. Make slot A the same as slot B ⚠️

The installer operates only when **slot A is active**. On the lab tablet, slot A had older firmware than slot B. Thus 30 partitions of slot A got the same bytes as slot B:

- 15 partitions with `fastboot flash <p>_a`. Fill each image with zeros to the full partition size before the flash.
- 15 critical partitions with [tools/opd2415/ram-copy-a.py](tools/opd2415/ram-copy-a.py) in the RAM installer. These include xbl, tz and abl. ABL does not let fastboot write them. Run the script with `--dry-run` first.

Follow [Slot A alignment](docs/OPD2415-PORT.en.md#slot-a-alignment) exactly. If each slot A partition is already the same as slot B, do not do this step.

### 5. Change to slot A ⚠️

1. Put the slot A boot images in one directory: `boot_a.img`, `init_boot_a.img` and `vendor_boot_a.img` from your dumps. This directory is the `--android-backup` directory.
2. Write the RAM installer to `boot_a`. Then an unwanted boot of slot A cannot start Android with incorrect metadata:
   ```sh
   fastboot -s <SN> flash boot_a <bundle>/installer.img
   ```
3. Make slot A active. Then restart to the bootloader. Do not do a normal restart here:
   ```sh
   fastboot -s <SN> --set-active=a
   fastboot -s <SN> reboot bootloader
   ```
4. Check the slot and the retry count:
   ```sh
   fastboot -s <SN> getvar current-slot
   fastboot -s <SN> getvar slot-retry-count:a
   ```
   The current slot must be `a`.

Before the install, each normal boot of slot A uses one retry. The maximum is 7. Do as few normal boots as possible. Refer to [Boot path and retry count](docs/OPD2415-PORT.en.md#boot-path-and-retry-count).

### 6. Do the three gates (read-only)

| Gate | Command | Result to get |
|---|---|---|
| A | `python3 tools/install inspect --serial <SN> --bundle <bundle> --lab-inspect-current-gpt` | The model check passes. The installer reads `oplusboot.prjname=24976` |
| B | `fastboot -s <SN> boot <build>/boot.img` (diagnostic image) | XNU runs for approximately 300 s, then restarts. Hold Volume Down to stop in fastboot |
| C | `python3 tools/install install --serial <SN> --bundle <bundle> --layout linux-macos --work <new dir> --lab-replace-foreign-gpt --android-backup <dir>` | Only `PLAN` lines, then `Returned to fastboot without issuing storage write commands` |

> [!IMPORTANT]
> `--lab-replace-foreign-gpt` accepts only one GPT: the Ubuntu dual-boot GPT of the lab tablet. `LAB_FOREIGN_GPT` in `tools/installer/layout.py` records it. On a different tablet, read your GPT in read-only mode first. Then change the constant and its test. Also compare LUN0 entries 6–9 with the values in `boards/erhai/board.toml`.

### 7. Prepare Ubuntu for the install (optional) ⚠️

The install erases the old Ubuntu partitions. To start Ubuntu from the UniXNU menu after the install, prepare it before the install. Use the `erhai-migrate` kit in [tools/opd2415/ubuntu-migrate/](tools/opd2415/ubuntu-migrate/README.md):

1. Run `sudo python3 ./erhai-migrate check`. The output must be `READY to apply`.
2. Install a kernel with `CONFIG_GUNYAH_WATCHDOG=y`. Without this option, Ubuntu restarts approximately 32 s after each UniXNU boot. [WATCHDOG-KERNEL.md](tools/opd2415/ubuntu-migrate/WATCHDOG-KERNEL.md) tells how to build it on the tablet.
3. Run `sudo python3 ./erhai-migrate apply`.
4. Do the test boot with Wi-Fi off. Then run `verify-sdam`. The result must be `ZERO`.
5. Make the final backup: `rootfs.tar.zst`, `home.tar.zst`, `esp.img` and `SHA256SUMS`. Before the backup, make sure that `/home` fits in `linux_data` (approximately 162.7 GiB).
6. Copy the final backup to the computer. Check the copy.

[Ubuntu migration and backup](docs/OPD2415-PORT.en.md#ubuntu-migration-and-backup) gives the details.

To start Ubuntu before the install without a slot A retry, do these steps:
1. In Ubuntu, run `sudo reboot bootloader`.
2. On the computer, run `fastboot -s <SN> boot boot_b.img`.

### 8. Install ⚠️

Make sure that these conditions are true:
- Slot A is active.
- The tablet is in bootloader fastboot.
- The battery charge is 80 % or more.
- Gate C passed with this bundle.

Run the install:

```sh
python3 tools/install install --serial <SN> --bundle <bundle> --layout linux-macos \
  --work <new private dir> --lab-replace-foreign-gpt \
  --android-backup <dir with boot_a.img, init_boot_a.img, vendor_boot_a.img> --erase-android
```

The installer does these steps:
1. It copies the GPT and the boot images to `--work/backup/`.
2. It writes the new partition table.
3. It writes the macOS partitions.
4. It does a test boot from RAM.
5. It writes `boot_a` last.

With usbipd, `macos_root` takes approximately 28 minutes. Then `macos_data` shows no progress for approximately 5 minutes, because the bootloader erases the full partition.

**If the install stops before the end:**
1. Keep the `--work` directory.
2. Put the tablet in bootloader fastboot.
3. Run `resume` without `--erase-android`. This run only reads the tablet:
   ```sh
   python3 tools/install resume --serial <SN> --bundle <bundle> --work <same dir>
   ```
4. Run `resume` with `--erase-android`:
   ```sh
   python3 tools/install resume --serial <SN> --bundle <bundle> --work <same dir> --erase-android
   ```

After the install, run `fastboot -s <SN> reboot`. Select **macOS** in the UniXNU menu. To show the menu, hold a volume key when the tablet starts.

### 9. Restore Ubuntu (optional) ⚠️

After the install, `linux_rootfs` and `linux_data` are empty. This procedure is the fast one:

1. On the computer, make the root image from your backup. You do not need root. You need e2fsprogs 1.47.1 or later with libarchive:
   ```sh
   tools/opd2415/build-ubuntu-images.sh <checked backup dir> <out>
   img2simg -s <out>/linux_rootfs.img <out>/linux_rootfs.simg
   ```
2. Put the tablet in bootloader fastboot.
3. Write the root file system only. With usbipd, this takes approximately 20 minutes:
   ```sh
   fastboot -s <SN> erase linux_rootfs
   fastboot -s <SN> -S 256M flash linux_rootfs <out>/linux_rootfs.simg
   fastboot -s <SN> reboot
   ```
4. Select **Ubuntu** in the UniXNU menu.
5. At the login screen, push **Ctrl+Alt+F3**. Enter your user name and password on the text console. Do not start the desktop, because `/home` is empty.
6. Connect the backup SSD. Find its partition and mount it:
   ```sh
   lsblk -o NAME,SIZE,FSTYPE,LABEL
   sudo mkdir -p /mnt/ssd && sudo mount /dev/sdX1 /mnt/ssd
   ```
7. Run [restore-home-on-tablet.sh](tools/opd2415/restore-home-on-tablet.sh) without `--format`. This run only does checks:
   ```sh
   sudo bash restore-home-on-tablet.sh /mnt/ssd/<backup folder>
   ```
8. If all checks pass, run the script with `--format`. Then restart:
   ```sh
   sudo bash restore-home-on-tablet.sh /mnt/ssd/<backup folder> --format
   sudo reboot
   ```
9. In Ubuntu, run `findmnt / /home`. Make sure that `/` is on `linux_rootfs` and `/home` is on `linux_data`.
10. Run `sudo erhai-uefi status`. The result must be OK.

### 10. Check macOS

1. In macOS Terminal, check the Bluetooth firmware:
   ```sh
   sysctl -a | grep -i piano_bt
   ```
2. Check the screen modes. Each mode must show 120 Hz:
   ```sh
   erhai-bench modes
   ```

To change to the other system, use the UniXNU menu, the macOS menu bar app, or `boot-switch` in Ubuntu.

### 11. Mark slot A successful ⚠️

Do this step immediately after the install and after each update that writes `boot_a`.

No Android service runs on the tablet after the install. Thus nothing sets the "successful" bit of slot A. The bootloader then takes one retry from slot A at each boot. When no retries remain, it starts slot B. On the lab tablet, slot B held the old Ubuntu boot chain, and the tablet started a boot loop.

1. In Ubuntu, set bit 54 ("successful") of `boot_a`, and copy `boot_a` to `boot_b`. [State 5 of the agent guide](docs/OPD2415-AGENT-INSTALL.md#state-5-slot-health-after-each-install-or-update) gives the script. The script does all checks first, and it keeps a backup of the old `boot_b`.
2. Run `sudo reboot bootloader`. Then make sure that `getvar slot-successful:a` is `yes`.
3. Do two normal boots. After each boot, read `slot-retry-count:a` in fastboot. The value must not decrease.

If slot A fails later, slot B then starts the same UniXNU menu, not a boot loop.

## Update macOS

An update changes the boot files on the ESP. If the Stage 0 or the board UEFI changed, it also writes `boot_a`, after a trial boot. It does not install the system again, and it keeps your files.

1. Build a new bundle from the new source (step 3). For an update only, add `--update-only` (0.12.0 or later). Then the build writes `update-<layout>` with only the boot files, and it does not make the disk image. The 0.12.0 update build took 45 minutes. Use that directory as `<new bundle>`.
2. Put the tablet in bootloader fastboot.
3. Run the update without `--execute`. This run only reads the tablet and shows the plan:
   ```sh
   python3 tools/install update --serial <SN> --bundle <new bundle> --work <dir>
   ```
4. Run the update with `--execute` ⚠️:
   ```sh
   python3 tools/install update --serial <SN> --bundle <new bundle> --work <dir> --execute
   ```
   If the update writes `boot_a`, the tablet does a trial boot. It can start macOS, then it resets into fastboot after a maximum of 180 s. Do not touch the tablet during this time.
5. If the update wrote `boot_a`, do [step 11](#11-mark-slot-a-successful-) again.

After the update to 0.12.x from 0.11.x or earlier, turn on the battery history again. Version 0.12.1 and later also stop PerfPowerServices from using one CPU core all the time. In macOS Terminal, run these commands, then restart:

```sh
sudo launchctl enable system/com.apple.PerfPowerServices
sudo launchctl enable system/com.apple.PerfPowerServicesExtended
```

The plan stops with an error if the new bundle needs a full install. A different system volume or memory map needs a full install.

The update keeps the old kernel as `BOOT.PREV.BIN`. If the new kernel does not boot, the boot menu starts the old kernel. The update from 0.6.1 to 0.6.3 changed only `BOOT.BIN`. It took less than 5 minutes. The update from 0.6.3 to 0.7.1 also changed the board UEFI in `boot_a`. It took approximately 6 minutes, with the trial boot.

### From 0.7.x to 0.8 or later

Version 0.8.0 put the macOS root and data partitions into one `macos` partition. `tools/install update` cannot change 0.7.x to that layout. Upstream also removed the support for the earlier layout. This fork keeps it (commit "lab: installer keeps Android and Linux over the earlier two-partition macOS layout"). Thus `install --keep-android-linux` replaces only the two macOS partitions. Partitions 1 to 19 stay the same, and Ubuntu stays. The macOS user data is erased.

1. Get an Android backup of `boot_a`, `init_boot_a` and `vendor_boot_a` (stock images). The installer needs them with `--android-backup <dir>` when the migrated Ubuntu has no `erhai-switch` archive.
2. Make sure that slot A is active and not unbootable. If not, run `fastboot -s <SN> --set-active=a` ⚠️.
3. Run `tools/install install --keep-android-linux` without `--execute` and examine the plan. Then run it with `--execute` ⚠️.
4. Do [step 11](#11-mark-slot-a-successful-) again, because the install wrote `boot_a`.

On the lab tablet (2026-12-14), this changed 0.7.3 to 0.10.1. Partition 20 became `macos`, sectors 66074624 to 124196858.

### Slot health service

Nothing on this tablet marks the boot slot successful, and each write of `boot_a` clears the mark. Then ABL counts down the retries of slot A at each boot, and at 0 it starts slot B. The lab Ubuntu has a oneshot service, `erhai-slot-healthy.service`. It starts 90 s after each Ubuntu boot and sets the successful bit of the active slot if it is clear. It does nothing if no slot or both slots are active, if the slot is unbootable or if `sgdisk -v` finds a problem. The runbook is `runbooks/erhai-slot-healthy-install.sh` in the lab notes.

## If a problem occurs

| Problem | Action |
|---|---|
| You must get to fastboot | Hold Volume Down and Power. Or select `Fastboot`, the last item in the UniXNU menu |
| The install stopped before the end | Do the `resume` procedure in [step 8](#8-install-). Keep the `--work` directory |
| The tablet starts slot B and does a boot loop | Hold Volume Down at the reset to get fastboot. Run `fastboot -s <SN> --set-active=a`. Then do [step 11](#11-mark-slot-a-successful-) |
| The slot A retry count is low | Read `slot-retry-count:a` in fastboot before each normal boot. Stop at 3 or less. Refer to [the details](docs/OPD2415-PORT.en.md#boot-path-and-retry-count) |
| AirDrop finds no device | Sign out of the Apple ID, and set AirDrop to "Everyone". Refer to [AirDrop and the Apple ID](#airdrop-and-the-apple-id) |
| The keyboard cover is not in the Bluetooth list | Pair it with a CoreBluetooth scan. Refer to [Keyboard cover over Bluetooth](#keyboard-cover-over-bluetooth) |
| An app stops at launch at random (for example Ghostty) | Update to 0.11.1 or later (upstream issue #271) |
| A new Ubuntu kernel does not boot | In a Ubuntu that starts, run `sudo /usr/lib/erhai-migrate/erhai-uefi rollback` |
| Android or GPT recovery | Refer to [installation](docs/INSTALL.en.md#installation-stopped-midway) |
| Nothing else operates | Use EDL with the stock firmware package for your firmware version |

## Files for this port

| Path | Contents |
|---|---|
| [PORT-OPD2415.md](PORT-OPD2415.md) | Board differences, bring-up gates, ADSP firmware slot, charging limits |
| [docs/OPD2415-PORT.en.md](docs/OPD2415-PORT.en.md) | The full lab procedure with each check |
| [docs/OPD2415-DIAGNOSTICS.md](docs/OPD2415-DIAGNOSTICS.md) | Commands and measured results for the screen, GPU, stylus and Bluetooth |
| [docs/OPD2415-AGENT-INSTALL.md](docs/OPD2415-AGENT-INSTALL.md) | Procedure for AI agents: build, install, update, merge upstream, slot health and recovery |
| [tools/opd2415/](tools/opd2415/) | Scripts for slot alignment, Ubuntu migration, image build and `/home` restore |
| [UPSTREAM-README.md](UPSTREAM-README.md) | The upstream README for the Pad 2 Pro |

## Credits

**[yzddmr6](https://github.com/yzddmr6)** and the upstream contributors wrote the macOS port. This repository keeps their full history. The contributors are [bigshezhang](https://github.com/bigshezhang), [EnglandLobster](https://github.com/EnglandLobster), leozhang, [xtyxtyx](https://github.com/xtyxtyx), [Jack4A](https://github.com/Jack4A), [linux0922](https://github.com/linux0922) and [wuyi-levard](https://github.com/wuyi-levard). Please think about [sponsoring upstream](SPONSORS.md).

[nadelacruz-00](https://github.com/nadelacruz-00) made the OPD2415 changes, with help from Claude (Anthropic). The Ubuntu side of the dual boot uses TheMojoMan's erhai kernel.

## License and disclaimer

The license terms are the same as upstream. Refer to [NOTICE](NOTICE) and [LICENSES/](LICENSES/).

This repository does not contain Apple files. You build the bundle yourself. The stock firmware in the repository includes the OPD2415 `bdwlan.elf`. Its label records only where it came from. The label gives no rights.

This project has no relation to Apple, Qualcomm, OnePlus or the upstream project. You use it at your own risk. Read the [upstream disclaimer](UPSTREAM-README.md#disclaimer).
