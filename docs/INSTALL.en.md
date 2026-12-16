<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
# Installation, upgrades and recovery

[中文](INSTALL.md)

This page covers the first installation, moving to a new version, and getting back when something goes wrong. Other questions are in the [FAQ](FAQ.en.md).

> [!CAUTION]
> Installation erases all data on the tablet: Android, Linux and macOS user data are all lost. The installer backs up only the partition table and boot partitions, not your files. Back up yourself first.

> [!TIP]
> To let an AI coding assistant guide building, fresh installation, or lossless upgrades interactively, give it [AGENT-INSTALL](AGENT-INSTALL.md) (written in Chinese).

## Preparation

**Tablet**: OnePlus Pad 2 Pro, model OPD2413 (the same tablet flashed with the global OxygenOS, whose project ID becomes 24976, also works), 256 GB or 512 GB version (12 GB or 16 GB of RAM), with the bootloader unlocked and slot A active. Ubuntu does not need to be installed first. For the OnePlus Pad 3 (OPD2415) lab port, first read the [OPD2415 bring-up](OPD2415-PORT.en.md).

**Stock system version**: development and testing use ColorOS 16 `OPD2413_11.C.34_1340_202607031844`, the update package the bundled stock firmware comes from; installation on ColorOS 15 (`A.25`) has also reached the macOS desktop. Do not move to ColorOS 17, for the reason in [switching across systems](#switching-across-systems).

If slot B is active (`fastboot getvar current-slot` shows `b`, common after the tablet has taken a system update), do not switch with `fastboot --set-active=a`: it does not swap the vbmeta partitions' types, so the installer refuses, and slot A still holds the older Android. Instead, in the stock system on slot B, install the full package of the same version from Settings → Software update → Local install; the system writes it to slot A and restarts from slot A. Start the installation once `current-slot` reads `a`.

**Computer**:

| Purpose | Requirements |
| --- | --- |
| Building the bundle | An x86_64 Linux computer with KVM (an Apple Silicon Mac cannot build the system disk yet). See the [build requirements](BUILD.en.md) for tools, inputs and disk space |
| Apple developer files | The iPhoneOS SDK from Xcode 26.5, the macOS SDK from Xcode 26.1 and Kernel Debug Kit 26.5.2, downloaded from the Apple Developer website, which requires signing in; where to put them is in [build inputs](BUILD.en.md#inputs) |
| Installing | A Linux or macOS computer with Python 3.11 or later, fastboot and permission to access USB serial devices. The same computer can build and install the bundle |
| Connection | A USB-C data cable |
| Source | The [latest release](https://github.com/yzddmr6/onepluspad-2pro-macos/releases/latest) tag of this repository (`git clone --branch <release tag>`); the `dev` branch is work in progress, not for installing |

On Linux, install the udev rule once. It lets the installer access the tablet's serial port and keeps ModemManager away from that port; without it, or with an older copy, the installer stops before booting the tablet.

```sh
sudo install -m 644 tools/installer/70-onepluspad-2pro-macos-installer.rules /etc/udev/rules.d/
sudo udevadm control --reload
```

**Entering fastboot**: installation, upgrades and recovery all start from bootloader fastboot, not fastbootd. Use the same method you used to enter fastboot when unlocking the bootloader; with Ubuntu installed you can also run `sudo reboot bootloader` in Ubuntu. If the tablet does not respond at all, hold the power key to force a restart.

**Building the bundle**: the bundle contains Apple files and outputs tied to a memory map and cannot be distributed; tablets with the same memory map can share one bundle (identity is generated per tablet at installation), while a different memory map requires rebuilding, see [Target memory map](BUILD.en.md#target-memory-map). Prepare the inputs directory as [build inputs](BUILD.en.md#inputs) describes, put the tablet in fastboot connected to the computer, then run (`--layout` accepts `macos`, `android-macos`, `linux-macos` or `android-linux-macos`):

```sh
tools/build bundle --inputs /path/to/inputs --output /path/to/build --layout macos --serial DEVICE_SERIAL
```

Midway the command starts the tablet once to read its memory map, and does not touch it again; with a memory map already in the inputs directory, `--serial` can be left out. The bundle is in `/path/to/build/bundle-<layout>`. On a 12-core computer with 32 GB of memory it takes about an hour, not counting downloads; the inputs take about 40 GB and the build directory about 70 GB. The step-by-step commands are in [building](BUILD.en.md#step-by-step-developers).

**What gets erased and what is never written**:

| Partition | During installation |
| --- | --- |
| Android `userdata`, `metadata` | Erased; `userdata` defaults to 16 GiB in all four layouts, or set a custom size with `--android-gib` |
| Space after `userdata` | Repartitioned into the three macOS partitions (`macos_esp`, `macos_nvram`, `macos`); layouts with Linux default to an equal split (`60 GiB` `linux_rootfs` + `linux_data`) or a custom `--linux-gib` (>= 68 GiB) |
| `boot_a` | Parked with the RAM installer first; once all partitions and ESP files are written and verified by a `fastboot boot` trial boot, flashed once with the Stage 0 image and read back in full |
| `init_boot_a`, `vendor_boot_a` | Never written by installation or upgrades (installation on Android layouts refuses if modified and prompts to restore stock Android first); flashed back with the stock triplet when restoring Android |
| Stock bootloaders and firmware (xbl, abl, tz, hyp, aop, devcfg, uefi), Android system partitions, slot B, vbmeta, persist and calibration partitions, dtbo, recovery, misc | Never written by installation or upgrades |

## Installation

Leave the tablet in bootloader fastboot, connected to the computer. Preview read-only first, without `--erase-android`:

```sh
python3 tools/install --serial DEVICE_SERIAL --bundle /path/to/build/bundle-macos \
  --layout macos --work /path/to/private-install
```

The preview temporarily boots the RAM installer with `fastboot boot`, checks the model, project ID, device identity and partition table over USB serial, prints the new layout and the write commands, then returns to fastboot without writing. Linux and macOS hosts pick the port by the tablet serial number. To select it manually, pass `--port /dev/ttyACM0` on Linux or `--port /dev/cu.usbmodem…` on macOS.

When it looks right, add `--erase-android` to execute. **This repartitioning installation destroys Android, Linux and macOS user data.** Before any write, the installer backs up the partition table and boot partitions to `--work/backup/` and checks the transfers; see [where the backups are](#where-the-backups-are). The stock Android triplet comes from the `erhai-switch` archive (mounted read-only) when Linux is already installed, and is the current triplet on a stock layout; if the boot partitions were modified, or macOS alone was installed before, supply `--android-backup /path/to/original-android` with this tablet's original `boot_a.img`, `init_boot_a.img` and `vendor_boot_a.img`. A modified boot image is not a stock backup. Keep `--work` outside the project checkout and use a new directory for every installation; never overwrite an earlier backup.

To start a chosen system on the first boot after installation or `resume`, pass `--next-boot macos|linux|android` (must be included in the selected layout); the request is one-shot and leaves the menu default unchanged.

The installer supports both 256 GB and 512 GB UFS geometries (`--disk-gib 256|512` or `--disk-sectors`, with optional `--android-gib` / `--linux-gib` matched when building the bundle) as well as existing single-, dual- and triple-boot layouts, and rejects anything else. On default 512 GB settings, the four layouts divide storage like this:

| `--layout` | Allocation | At power-on |
| --- | --- | --- |
| `macos` | 16 GiB `userdata` placeholder; 1 GiB ESP, 8 MiB NVRAM, about 443 GiB macOS system disk | Starts macOS by default; hold a Volume key for the boot menu |
| `android-macos` | 16 GiB Android `userdata`; 1 GiB ESP, 8 MiB NVRAM, about 443 GiB macOS system disk | Unified menu switches between macOS and stock Android |
| `linux-macos` | 16 GiB `userdata` placeholder; 60 GiB Linux system + about 162 GiB Linux data; 1 GiB ESP, 8 MiB NVRAM, about 221 GiB macOS system disk | Unified menu switches between macOS and Ubuntu (UEFI direct) |
| `android-linux-macos` | 16 GiB Android `userdata`; 60 GiB Linux system + about 162 GiB Linux data; 1 GiB ESP, 8 MiB NVRAM, about 221 GiB macOS system disk | Unified menu switches across macOS, Ubuntu and stock Android |

Each tablet's identity is generated at installation: on the computer the installer generates a random ECID (XNU derives the hardware UUID from it, and the Bluetooth address follows from it), a locally administered Wi‑Fi address (also used as NVRAM ROM), a 10-character serial number and a 17-character MLB, writes them in v2 format to `EFI/DARWIN/IDENTITY.BIN` on the ESP, and at startup the loader puts them into the device tree and NVRAM; a copy stays in `--work/identity/`. Tablets with the same memory map can therefore share one bundle with distinct hardware identities and network addresses, while a different memory map requires rebuilding; see [Target memory map](BUILD.en.md#target-memory-map). A reinstallation generates a new identity.

Auto-brightness and auto-rotation use this tablet's sensor calibration pack: in the read-only RAM environment the installer reads the sensor registry from `persist` and the SoC identity, combines them with the bundled stock sensor configuration and writes the pack to the ESP. If they cannot be read, it warns and carries on without auto-brightness and auto-rotation; a later [upgrade](#upgrade) with the same bundle tries again.

### macOS only

```sh
python3 tools/install --serial DEVICE_SERIAL --bundle /path/to/build/bundle-macos \
  --layout macos --work /path/to/private-install --erase-android
```

After the backup, the installer parks the RAM installer in `boot_a` and reads it back, changes the partition table, erases `userdata` and `metadata`, writes the three macOS partitions (`macos_esp`; zeroing `macos_nvram`; the system disk's store on `macos`, its header last) and per-tablet identity/sensor files, verifies a healthy default boot of the new `boot_a` via `fastboot boot`, and finally flashes `boot_a` once, verifies its full SHA-256 readback and restarts into the desktop; the default account is in the [FAQ](FAQ.en.md#what-are-the-default-account-and-password).

### Multi-boot

1. Install with the chosen layout (`android-macos`, `linux-macos` or `android-linux-macos`):

   ```sh
   python3 tools/install --serial DEVICE_SERIAL --bundle /path/to/build/bundle-android-linux-macos \
     --layout android-linux-macos --work /path/to/private-install --erase-android
   ```

   On layouts with Android, `tools/boot-hook.py --android` preserves the stock Android v4 kernel inside `boot_a`; charger and recovery modes jump directly to the stock kernel.

2. On layouts with Linux, after installation completes, stage `tools/boot-switch/linux/install` (`DESTDIR=<mounted-rootfs>`) into your Ubuntu rootfs so `/boot/erhai/` is populated, then erase and flash `linux_rootfs` and `linux_data` using the `fastboot` commands printed at the end without touching `boot_a`.

3. Everyday switching: hold a Volume key at power-on to open the `UniXNU` menu, or run `sudo boot-switch next macos|linux|android|menu` inside macOS or Ubuntu; in Ubuntu, inspect or change the default entry with `boot-switch list` and `sudo boot-switch default macos|linux|android` (`macos_esp` stays read-only under macOS, so change defaults from Ubuntu or by editing `unixnu.toml`). With more than one system the menu counts down 5 seconds before it boots the default entry; the length is `timeout` (seconds, 0 to boot without stopping) in the `[boot]` section of `EFI/UniXNU/unixnu.toml`, changed from Ubuntu or by editing that file, and an update keeps it.

## Upgrade

To move an installed system to a new version, use `tools/install update`. **It updates only the boot components (the ESP files and, when Stage 0 or board UEFI changes, re-hooks `boot_a` losslessly): it does not erase Android, write the system disk on the `macos` partition, or change the partition table**, so your files and settings stay. A version whose system disk itself changes (Apple's system, where the cryptexes go or the scripts that lay out the disk) cannot be applied this way; the installer refuses. Then you can [reinstall macOS only](#reinstalling-macos-only) and keep Android and Linux, or install anew as described under [Installation](#installation).

| Content | During an upgrade |
| --- | --- |
| `BOOT.BIN`, `VERSION`, `UniXNU.efi` (and `Ext4Dxe.efi` on Linux layouts) on the ESP | Existing `BOOT.BIN` and `UniXNU.efi` are rotated to `BOOT.PREV.BIN` and `UniXNU.prev.efi` before the new files are atomically renamed into place |
| `boot_a` | Left untouched when unchanged; when `stage0` or board UEFI differs on a unified-Stage-0 install, backs up the existing `boot_a`, parks the RAM installer in `boot_a`, re-hooks while keeping any embedded Android kernel, runs a PMIC SDAM2 guard counter `fastboot boot` trial check, and flashes + verifies full SHA-256 readback |
| `EFI/UniXNU/unixnu.toml` on the ESP | Preserved unchanged; never overwritten or seeded during an upgrade |
| Other firmware, calibration files and the identity file on the ESP | Kept; a missing sensor calibration pack is added |
| NVRAM (`macos_nvram`), system disk (`macos`, with your files and settings), Android, Linux, partition table | Untouched |

The project's own components (graphics plugin, Wi‑Fi and Bluetooth services, camera app, command-line tools, peripheral firmware) live in the read-only project image in `BOOT.BIN`, with the programs under `/opt/erhai`; the commands in `/usr/local/bin` and the app in the Applications folder are links to it, checked at each boot, and those directories stay writable.

The installer decides from the installed `VERSION` whether an upgrade applies; if not, it refuses and writes nothing:

- `boot_a` must already carry unified Stage 0 (legacy direct-boot or stock `boot_a` images are still refused with a prompt to reinstall); when `stage0` or `uefi-esp` changes on a unified install, `update` automatically re-hooks and verifies `boot_a` in place without reinstalling.
- The new bundle's system disk must match the installed one. The installer checks the system's code identity (the code-signing hashes of all its programs), its build inputs (the Apple system images, the files on the system disk and the scripts that assemble it) and the system disk's size, not the image bytes, so a fresh clone or a rebuild in another directory still upgrades in place. Changing the system or the system disk's size needs a new installation.
- Without a recognizable `VERSION` on the ESP it refuses rather than guess compatibility.

Build the new version's bundle as in [preparation](#preparation), with the installed layout. For an upgrade alone, add `--update-only` to `tools/build bundle`: it writes `update-<layout>` with only the boot components an upgrade uses, without the system disk's two sparse images and the whole-ESP image (over 20 GB less), and it serves `update` only. Put the tablet in fastboot, preview, then execute:

```sh
python3 tools/install update --serial DEVICE_SERIAL --bundle /path/to/new-bundle \
  --work /path/to/private-update
python3 tools/install update --serial DEVICE_SERIAL --bundle /path/to/new-bundle \
  --work /path/to/private-update --execute
```

Both commands first show the installed and the new version, including the project image identity `project_sha256`. Executing first backs up the replaced ESP boot files to `--work/update-backup/<time>/` (one directory per upgrade, so the same `--work` can be reused); it then rotates the previous `BOOT.BIN` / `UniXNU.efi` to `.PREV`, writes `.NEW` files, syncs and renames them; if `stage0` or board UEFI changed from `boot_a`, it also backs up `boot_a`, parks the RAM installer in `boot_a`, trial-boots `boot-target.img` to verify PMIC SDAM2 guard counter clearance, and flashes and reads back `boot_a` (rolling back both ESP files and original `boot_a` on failure); a missing sensor calibration pack is added. When it finishes, the tablet restarts into the new version.

**Rolling back**: repeated failed boots automatically fall back to the `.PREV` payload and pause on the menu (see [Boot guard and fallback](ARCHITECTURE.en.md#boot-guard-and-fallback)); you can also keep the old bundle and run `update` again with it to put the old files back.

### Reinstalling macOS only

When `update` cannot apply a version, you can reinstall macOS alone and keep Android and Linux with their data: add `--keep-android-linux` to the installation command, with the `--layout` that is installed, preview first, then execute with `--execute`.

```sh
python3 tools/install --serial DEVICE_SERIAL --bundle /path/to/new-bundle \
  --layout android-linux-macos --work /path/to/private-install --keep-android-linux
python3 tools/install --serial DEVICE_SERIAL --bundle /path/to/new-bundle \
  --layout android-linux-macos --work /path/to/private-install --keep-android-linux --execute
```

| Content | When reinstalling macOS only |
| --- | --- |
| The partition table (the stock partitions, `userdata`, `linux_*`, `macos_esp`, `macos_nvram`, `macos`) | Unchanged: position, type, name, unique GUID and attributes |
| Android and Linux data (`userdata`, `metadata`, `linux_*`) | Not erased, kept; the installer does not ask you to reflash Linux at the end |
| The macOS system disk, ESP and NVRAM | Rewritten as in a new installation: the system disk's store first and its header last; the ESP gets the new bundle's contents; NVRAM is zeroed. **Your files and settings in macOS are erased**, so back them up first |
| The tablet's identity (serial number, MLB, ECID, Wi‑Fi and Bluetooth addresses) and the menu configuration `EFI/UniXNU/unixnu.toml` | Kept as in an upgrade: read from the ESP in the preview and before any write, and written back after the ESP is rewritten. Every installation writes an identity file, so when the ESP has no readable one the installer refuses and writes nothing: usually an earlier reinstall of macOS stopped before writing the identity back, and `resume` with that run's bundle and `--work` finishes it |
| `boot_a` | Left as it is when it already carries the new bundle's Stage 0 and board UEFI; otherwise re-hooked as in an upgrade: the RAM installer is parked first, and the new image is written after a verified temporary boot and read back in full |

Before any write, the installer backs up the partition table and boot partitions to `--work/backup/` as usual; the stock Android boot partitions come from the same source as in an [installation](#installation): the `erhai-switch` archive when Linux is installed; layouts without Linux (`android-macos`, `macos`) have no such archive and need `--android-backup` with this tablet's original three boot partitions. Whether `--layout` has Android must match `boot_a`: the installation neither adds nor drops Android, and refuses a mismatch. The installer proceeds only on a tablet with macOS installed whose partitions are exactly where the bundle's plan puts them. If the tablet was installed with `--android-gib` or `--linux-gib`, pass the same values and build the bundle with them; when anything would move, the installer names the partition, refuses and writes nothing. If it stops midway, run `resume` with the same bundle and the same `--work`, again executing with `--execute`.

## Recovery

Almost every recovery uses the backups saved on the computer during installation. First see where the tablet has stopped, then follow the matching section.

### Where the backups are

During installation and upgrades, the installer stores its backups on the computer in the directory given by `--work`:

| Location | Contents | When it is used |
| --- | --- | --- |
| `backup/gpt.bin`, `backup/table.txt`, `backup/backup.json` | The partition table from before installation and its record | Restoring the partition table when restoring Android |
| `backup/current/` | `boot_a.img`, `init_boot_a.img`, `vendor_boot_a.img` of slot A from before installation | Returning to the previous system while the partition table is still unchanged |
| `backup/android/` | The stock Android versions of these three boot partitions | Restoring Android; composing `boot_a` on the host for layouts with Android |
| `install-state.json` | How far the installation got | Resuming an interrupted installation |
| `identity/IDENTITY.BIN` | The v2 identity generated for this tablet at installation (ECID, Wi‑Fi address/ROM, serial number and MLB) | Record; restores the ESP's identity file should it be lost |
| `update-backup/<time>/` | `BOOT.BIN`, `VERSION`, `UniXNU.efi` and other replaced ESP files from before an upgrade (plus the prior `boot_a.img` when `boot_a` is updated) | Comparing and rolling back after a problem with an upgrade |

Keep the entire `--work` directory of every installation and upgrade, and the matching bundle (recovery uses its RAM installer `installer.img`). These backups are the only basis for restoring Android; they hold only the partition table and boot partitions, **not your files**. Slot B is not a recovery option.

### The tablet does not boot

Repeated failed boots are reset by the boot guard and fall back automatically to the previous payload (see [Boot guard and fallback](ARCHITECTURE.en.md#boot-guard-and-fallback)). If it keeps failing, hold a Volume key at power-on to open the menu and select `Fastboot`, or force a restart to [enter fastboot](#preparation) and then:

- **A problem right after an upgrade**: run `update` once with the old bundle; see rolling back under [upgrade](#upgrade).
- **Look at the tablet's current state first**: the command below is read-only; it starts the RAM installer, checks the model, prints the current partition table and returns to fastboot without writing.

  ```sh
  python3 tools/install inspect --serial DEVICE_SERIAL \
    --installer-image /path/to/bundle/installer.img
  ```

- **Return to stock Android**: see [restore Android](#restore-android). This erases data.
- **Install again**: follow [installation](#installation) from the start with a new `--work`. This erases data.

### Installation stopped midway

On an error the installer stops and does not retry writes. The tablet ends up in one of these states:

| Progress | Where the tablet stops | How to get back |
| --- | --- | --- |
| Read-only preview, or before any write | RAM installer; returns to fastboot when the session ends, or once the host has sent no command for 900 seconds | Nothing changed. `fastboot reboot` returns to the previous system |
| `boot_a` holds the RAM installer, partition table not yet changed | Every restart enters the RAM installer, which then returns to fastboot | Flash the saved `boot_a` back to return to the previous system (commands below) |
| Partition table written, erasing or flashing not finished | Same as above | Run `resume` with the same bundle and the same `--work` (below) |
| Partition table not completely written | Same as above | `resume` refuses. If the current table still passes inspection, restore the saved table with [restore Android](#restore-android); otherwise write nothing more, keep the whole `--work` directory, and open an issue with the installer's complete output |
| Final `boot_a` trial boot did not pass verification | Same as above (`boot_a` still holds the RAM installer) | Fix the issue and run `resume` with the same `--work`, or restore with [restore Android](#restore-android) |

If you are not sure whether the partition table has changed, run `inspect` from the previous section first. While the partition table is unchanged, flash the saved `boot_a` back:

```sh
fastboot -s DEVICE_SERIAL flash boot_a /path/to/private-install/backup/current/boot_a.img
fastboot -s DEVICE_SERIAL reboot
```

Once the partition table has been written, resume from fastboot (without `--erase-android` it only checks):

```sh
python3 tools/install resume --serial DEVICE_SERIAL --bundle /path/to/bundle \
  --work /path/to/private-install --erase-android
```

`resume` requires the geometry, types, names, unique GUIDs and attributes of the tablet's partition table to match the saved plan; it does not change the table or overwrite backups, and performs only the erases and flashes not yet recorded as complete. A step interrupted after it finished but before the host recorded it is repeated, so `resume` is only for a first installation whose partitions are not yet in use, never for Data volumes in daily use.

Before changing the partition table, the installer backs up the complete old `boot_a` and replaces it with the RAM installer, which carries an AVB footer and fills the partition, and reads the whole partition back before the table changes; any reset afterwards starts only the read-only RAM installer, never the old system on re-pointed partitions. When [reinstalling macOS only](#reinstalling-macos-only), `boot_a` stays as it is unless it needs re-hooking, and the table changes only the macOS partitions: a reset before or after `macos_esp` is written reaches the menu, Android and Ubuntu work as before, and macOS works once `resume` has finished; a reset while `macos_esp` is being written leaves the menu's FAT half written, so Android and Ubuntu are unreachable too until `resume` finishes from fastboot, though no data is lost. **Do not erase `boot_a` yourself**: this tablet's ABL refuses `fastboot boot` when `boot_a` lacks an AVB footer (`Load Error`), which would strand the installation. However slow a transfer is, the RAM session does not end while the host is still sending commands.

### Restore Android

Returns the tablet to the partition table from before installation and stock Android. **This erases `userdata` and `metadata`.** With the tablet in fastboot, omit `--erase-android` to see the recovery plan, then run:

```sh
python3 tools/install restore-android --serial DEVICE_SERIAL \
  --installer-image /path/to/installer.img --backup /path/to/private-install/backup \
  --erase-android
```

The installer checks the backup's device, disk and protected partitions, writes the RAM installer to `boot_a` and temporarily boots it to restore the saved partition table, then uses fastboot to erase `userdata` and `metadata` and flash back the stock slot-A triplet (`boot_a` last) before booting Android. It restores **the partition table saved before installation**: a backup from a dual- or three-system layout keeps those partitions. Erased Android files and earlier Linux or macOS file systems cannot be recovered. Complete Android setup again; keep the bootloader unlocked and the backups on the computer.

### Switching across systems

- **At startup**: hold a Volume key at power-on to open the `UniXNU` menu, move with Volume Up/Down and confirm with Power (`Fastboot` is at the bottom of the menu).
- **From inside a running OS**: run `sudo boot-switch next macos|linux|android|menu` inside macOS or Ubuntu and restart normally; switching writes only the one-shot request kept across resets in PMIC SDAM2 and never rewrites `boot_a`. In Ubuntu, inspect or change the default entry with `boot-switch list` and `sudo boot-switch default macos|linux|android`.
- **Do not take Android system updates (OTA)**: on a layout with Android, do not install ColorOS updates in stock Android. A virtual A/B update writes the new system in place into slot A's dynamic partitions, after which the menu's Android no longer starts; a later update may also overwrite `boot_a`, and the menu disappears. Do not move to ColorOS 17 either: community reports say its bootloader cannot enter fastboot, while installing, upgrading and recovering this project all start from fastboot; a tablet updated to it before its bootloader was unlocked can no longer be unlocked.
