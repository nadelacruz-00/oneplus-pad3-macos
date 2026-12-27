<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
# OnePlus Pad 3 (OPD2415) bring-up

> [!IMPORTANT]
> **This page is a record of the first install (0.6.1 to 0.7.x, December 2026). Do not use it for a new install.** The upstream installer supports the OPD2415 now. Refer to [Install](../README.md#install).
>
> The `--lab-*` options, `LAB_FOREIGN_GPT`, `stock_variant` and the slot-A pins on this page are not in the current code. To read or use them, check out commit `5195431`. The [slot A alignment](#slot-a-alignment), the [Ubuntu migration](#ubuntu-migration-and-backup) and the [Ubuntu restore](#ubuntu-restore) stay useful as reference.

This page records how the OnePlus Pad 3 (OPD2415, board `erhai`, OnePlus project 24976) was brought from a tablet running stock firmware on slot B with a third-party Ubuntu dual boot to the `linux-macos` layout of this port. It is written so that the same steps can be repeated. The differences from the Pad 2 Pro and the credits are in [PORT-OPD2415.md](../PORT-OPD2415.md). The general procedure, which this page does not repeat, is in [installation](INSTALL.en.md).

> [!CAUTION]
> This is a lab procedure for one tablet, not a supported installation. It erases the tablet, writes the slot A boot chain (xbl, tz, abl and others) and changes GPT attributes. A mistake in the boot chain can leave a tablet that only EDL can recover. Read the whole page before you start, keep the backups listed below, and check every value against your own tablet: numbers on this page are the lab tablet's.

Every step marked **[writes to tablet]** changes the tablet's storage: a flash, a dd, an erase, a GPT change, a format, or a change to the Ubuntu root file system. A normal reboot into slot A also changes the GPT (it uses up a retry; see [Boot path and retry count](#boot-path-and-retry-count)). Everything else is read-only or runs on the computer.

The OPD2415 helper scripts are in [tools/opd2415/](../tools/opd2415/):

| Script or document | What it does | Writes to the tablet |
| --- | --- | --- |
| [ram-copy-a.py](../tools/opd2415/ram-copy-a.py) | Copies 15 critical `<p>_b` partitions onto `<p>_a` with dd inside the RAM installer, with gates and a full re-hash | Pass 2 only, and not with `--dry-run` |
| [slot-b-remark.md](../tools/opd2415/slot-b-remark.md) | Sets slot B's successful bit again after a rollback to slot B | One `sgdisk -A` step |
| [ubuntu-migrate/](../tools/opd2415/ubuntu-migrate/README.md) | The `erhai-migrate` kit: prepares the Ubuntu root file system for UniXNU, with its own [backup](../tools/opd2415/ubuntu-migrate/UBUNTU-BACKUP.md) and [restore](../tools/opd2415/ubuntu-migrate/RESTORE.md) notes | `apply` and `revert` change files in Ubuntu's `/` |
| [build-ubuntu-images.sh](../tools/opd2415/build-ubuntu-images.sh) | Builds `linux_rootfs.img` and `linux_data.img` from the final backup on the computer, without root | No |
| [restore-home-on-tablet.sh](../tools/opd2415/restore-home-on-tablet.sh) | Restores `/home` onto `linux_data` from the backup SSD, inside the restored Ubuntu | Only with `--format` |

## Prerequisites and warnings

**Never install OxygenOS 16.0.3.500 or later** (anti-rollback). The lab tablet ran OPD2415 16.0.1.302 (EX01) on slot B. **Never use `fastboot --slot all`.** Never boot Android on slot A while it is being aligned or after the install.

**Tablet**: OPD2415, 512 GB. The bootloader is unlocked. `fastboot flashing unlock_critical` was run before the slot work (`fastboot oem device-info` then shows `Device critical unlocked: true`). On the lab tablet it did not wipe anything, but it may wipe on other firmware. Even critical-unlocked, the OnePlus ABL refuses `fastboot flash` of the critical partitions (see [Slot A alignment](#slot-a-alignment)).

**Battery**: at least 80 % for the install. The go/no-go rule for `--set-active=a` was 4.0 V or more. On the lab tablet it was done at about 3.87 V (54 %) with the user's explicit override, because Ubuntu on slot B charged slowly. Treat that as a deviation, not as the procedure.

**Backups before anything else**, on an external disk and a second copy on the computer:
- a raw dump of every partition of both slots and `sgdisk --backup` of every LUN (`sda` to `sdf`), taken read-only from Ubuntu on slot B, with a `SHA256SUMS` file;
- the full OTA zip of the firmware that runs on slot B (here 16.0.1.302 EX01), with its published MD5 checked;
- a file-level backup of Ubuntu (see [Ubuntu migration and backup](#ubuntu-migration-and-backup)).

**Computer**: the lab used Windows 11 with WSL2 (Ubuntu) as both build and install host. The bundle is built as [installation](INSTALL.en.md#preparation) and [building](BUILD.en.md) describe, with `--layout linux-macos`.

**WSL and USB**:
- Attach the tablet with `usbipd attach --wsl --busid <BUSID>` from Windows (after `usbipd bind` once). The tablet re-enumerates on every reboot and mode change (fastboot, RAM installer serial gadget), so you may need to attach again; `usbipd attach --wsl --auto-attach --busid <BUSID>` keeps doing it.
- The usbipd link reset after the RAM installer configures its serial gadget used to end the installer's serial server and panic the RAM kernel. The RAM installer on this branch reopens the port instead.
- The external SSD is `D:`, seen in WSL as `/mnt/d`. After the SSD is unplugged and plugged in again `/mnt/d` can go empty; remount it with `sudo mount -t drvfs D: /mnt/d`.
- exFAT on the SSD keeps no Unix owners, modes or xattrs. Store tar archives and images there, not file trees.

**Board differences already in this branch** (`boards/erhai/board.toml`): `project_id = "24976"`, the OPD2415 `super` and `userdata` geometry, the GPT pins for LUN0 entries 6-9 (see [Set-active and the GPT pins](#set-active-and-the-gpt-pins)), `[rtc] sdam_offset = 0xbc`, and `[power] stock_variant = "unknown"` (see [Known issues](#known-issues)).

## Slot A alignment

Gates A, B and C (see [Gates](#gates)) first passed read-only from slot B, before any of the writes below. The installer supports only active slot A, and writes `boot_a`. On the lab tablet slot A held older firmware than slot B: 30 of the A/B pairs (besides `boot` and `recovery`) differed from the 16.0.1.302 payload. Slot B matched the OTA exactly. Slot A was therefore made byte-identical to slot B before switching.

| Partitions | How | Why |
| --- | --- | --- |
| modem, dsp, bluetooth, vbmeta_system, vbmeta_vendor, pvmfw, spuservice, soccp_dcd, soccp_debug, pdp, pdp_cdb, shrm, cpucp, cpucp_dtb, featenabler | `fastboot flash <p>_a`, image padded to the full partition | ABL accepts these |
| imagefv, uefisecapp, qupfw, keymaster, devcfg, engineering_cdt, aop_config, aop, hyp, tz, uefi, abl, xbl_ramdump, xbl_config, xbl | dd from `<p>_b` inside the RAM installer ([ram-copy-a.py](../tools/opd2415/ram-copy-a.py)) | ABL answers `Flashing is not allowed for Critical Partitions` even when critical-unlocked, also after `reboot bootloader` |
| boot, recovery | Not copied | `boot_b` and `recovery_b` held the third-party boot chain and TWRP; `boot_a` is parked instead (below) |

Steps, with the tablet on slot B in bootloader fastboot:

1. On the computer, extract the 30 images from the OTA's `payload.bin`. For each partition, check that the image zero-padded to the partition size (`fastboot getvar partition-size:<p>_a`) has the same sha256 as your `<p>_b` dump. Write the expected-hash table that `ram-copy-a.py --expected` reads (its header gives the six columns).
2. Read-only drift check: boot the RAM installer (`fastboot boot <bundle>/installer.img`) and hash every A/B partition against the dumps. Every `_b` must equal the dump, and every `_a` must equal its old dump. Any mismatch is a stop.
3. **[writes to tablet]** Flash the 15 accepted partitions one at a time, in the order of the table, with `fastboot -s <SN> flash <p>_a <p>.img`. Pad each image to the full partition size first (`truncate -s <partition-size> <p>.img`): host fastboot moves an AVB footer it finds at the end of a short image to the end of the partition, so an unpadded `pvmfw` did not hash equal to `pvmfw_b` until it was flashed again padded. Check `getvar current-slot` is still `b` after each.
4. Read back the 15 from the RAM installer: each `<p>_a` must equal `<p>_b`.
5. Boot the RAM installer from slot B and run `ram-copy-a.py`, first with `--dry-run`, then **[writes to tablet]** without it:

   ```sh
   fastboot -s <SN> getvar current-slot        # must print b
   fastboot -s <SN> boot <bundle>/installer.img
   python3 tools/opd2415/ram-copy-a.py --serial <SN> --expected expected.txt --fastboot-slot-checked b --dry-run
   ```

   - Pass 0 (read-only) checks the session: the RAM installer on this tablet, nothing mounted, the tools present, `androidboot.slot_suffix=_b`, and the UFS boot LUN. `bBootLunEn` must read 2 (slot B's boot LUN, `xbl_b` on LUN2) before `xbl` or `xbl_config` may be written. The lab tablet read `0x2`.
   - Pass 1 (read-only) checks all 30 partitions before any write: each label exists once across LUNs and sits on its expected LUN, the size matches, every `_b` equals the expected hash, every fastboot-flashed `_a` is already aligned, every target `_a` holds its recorded old content, no target is read-only, and the xbl pair is never split.
   - Pass 2 (writes) re-hashes `_b` right before each copy, runs `dd if=<b> of=<a> bs=4096 conv=fsync`, flushes, drops caches and re-hashes `_a`. `xbl` goes last. It stops at the first failure.
   - Pass 3 (read-only) sweeps all 30 again.
   - Exit codes: 0 aligned (or dry run passed), 2 a check failed, 3 slot B drift or a slot or boot-LUN mismatch, 4 a transport error. An `IN-FLIGHT` line names a partition that may be partly written: do not activate slot A, and run again with `--only <p> --overwrite-drifted-a <p>`.

   On the lab tablet the write run gave 15/15 PASS and `SUMMARY targets aligned; slot B unchanged`.
6. Sweep every other A/B pair read-only: only the 30 aligned `_a` partitions may differ from the dumps.

## Set-active and the GPT pins

Before the switch:

1. Prepare the `--android-backup` directory: `boot_a.img`, `init_boot_a.img` and `vendor_boot_a.img` from the pre-alignment dumps, full partition size, hashes checked against the dump list. The installer needs them because `boot_a` is about to stop holding Android.
2. **[writes to tablet]** Park the RAM installer in `boot_a`: `fastboot -s <SN> flash boot_a <bundle>/installer.img`. It fills the partition and carries an AVB footer. Read `boot_a` back from the RAM installer: its sha256 must equal `installer.img`. Any later normal boot of slot A now starts only the read-only RAM installer, which returns to fastboot after its 900 s session, never stock Android over the wrong `super` metadata.
3. Prepare the rollback: [slot-b-remark.md](../tools/opd2415/slot-b-remark.md), and the retry-budget rule in [Boot path and retry count](#boot-path-and-retry-count).

Then **[writes to tablet]** switch the slot (`--set-active` rewrites GPT type GUIDs and attributes on every LUN):

```sh
fastboot -s <SN> --set-active=a
fastboot -s <SN> reboot bootloader     # never a plain reboot here
fastboot -s <SN> getvar current-slot   # a
fastboot -s <SN> getvar slot-successful:a; fastboot -s <SN> getvar slot-retry-count:a
fastboot -s <SN> getvar slot-successful:b; fastboot -s <SN> oem device-info
```

The first `reboot bootloader` is the first run of slot A's xbl, tz and abl. On the lab tablet it reached fastboot with slot A `successful: no`, `retry-count: 7`. Slot B kept `successful: yes`, so the slot-B re-mark was never needed. The boot LUN changed to 1 (`xbl_a`).

`--set-active` swaps the A/B partition type GUIDs and attribute bits of every `_a`/`_b` pair on every LUN. No LBA, name or unique GUID changes. On OPD2415 LUN0 the active slot then carries type `FE3AB853-5B66-4D4A-BF85-8D90AF1C2C4A` in `vbmeta_system` and `vbmeta_vendor`, the reverse of the OPD2413 values. The installer compares protected partitions exactly, so `board.toml` pins entries 6-9 to the slot-A-active types measured on the lab tablet (`[[installer.protected]]` 6-9 and the comment above them). Before your install, dump LUN0 read-only (`sgdisk --backup` and `sgdisk -p` from the RAM installer) and compare entries 6-9 with the pins. This is also why the install needs slot A active: on slot B the types would not match.

## Gates

No write happens until all three gates pass. Each boots the RAM installer or a kernel from RAM, and returns to fastboot without writing.

| Gate | Command | Passes when |
| --- | --- | --- |
| A | `python3 tools/install inspect --serial <SN> --bundle <bundle> --lab-inspect-current-gpt` | The model check passes, the command line holds `oplusboot.prjname=24976`, the GPT and memory map are read, and the tablet returns to fastboot |
| B | `fastboot -s <SN> boot <build>/boot.img` (the diagnostic image from `tools/build boot`) | XNU runs its full diagnostic boot (display, RAM, UFS read-only, thermal, keyboard, audio) and resets itself after about 300 s |
| C | `python3 tools/install install --serial <SN> --bundle <bundle> --layout linux-macos --work <new dir> --lab-replace-foreign-gpt --android-backup <dir>` (no `--erase-android`) | Only `PLAN` lines, then `Returned to fastboot without issuing storage write commands` |

- The gates first ran from slot B, before the alignment, with the lab flags `--lab-inspect-slot-b` (Gate A) and a read-only slot-B install preview (Gate C). Those flags refuse every write. Run all three again on slot A after the switch.
- Gate B ends in a self-reset into a normal boot. Hold Volume Down from the moment XNU's output stops so the reset lands in fastboot. On slot A that did not use up a retry.
- `--lab-replace-foreign-gpt` accepts only the exact GPT recorded in `tools/installer/layout.py` (`LAB_FOREIGN_GPT`: the disk GUID and partitions 15-18 of the lab tablet's Ubuntu dual boot, with their LBAs, names, types, unique GUIDs and flags). Another tablet has another table: read it read-only, review it, and change that constant and its test before Gate C. With `--erase-android` the flag also requires `--android-backup`.
- On slot A, Gate C first failed with `Protected partition 6 differs`. That is the type swap above, fixed by the pins. Another run timed out on the first serial reply. The installer now probes the RAM shell first (see [Install and recovery](#install-and-recovery)).
- Run Gate C again after every bundle rebuild.

## Ubuntu migration and backup

The install deletes partitions 15-18, Ubuntu included. Ubuntu is prepared first, so that the same root file system boots from the UniXNU menu's `type="linux"` entry after a file-level restore onto `linux_rootfs` and `linux_data`. The kit and its full description are in [tools/opd2415/ubuntu-migrate/](../tools/opd2415/ubuntu-migrate/README.md).

To reach Ubuntu while slot A is active and not installed yet, boot the old boot image without changing the slot: from Ubuntu `sudo reboot bootloader`, then `fastboot -s <SN> boot boot_b.img`. Wherever the kit README says "reboot through rEFInd", restart this way; a normal reboot lands in the parked RAM installer and uses up a slot-A retry (see [Boot path and retry count](#boot-path-and-retry-count)).

1. Copy the kit to the tablet, after `tools/opd2415/ubuntu-migrate/tools/snapshot-port.sh` has generated its `port/` folder. exFAT drops the executable bit, so start the scripts with `python3`.
2. `sudo python3 ./erhai-migrate check` (read-only). It must say `READY to apply`. Its `WIPE` items name what must be fixed before the install.
3. **[writes to tablet]** A kernel with `CONFIG_GUNYAH_WATCHDOG=y`. UniXNU hands off with the Gunyah watchdog armed (30 s bark, 32 s bite); a kernel without the driver resets about 32 s after every UniXNU boot. The lab built TheMojoMan's 7.3.6 kernel from the same source and configuration plus that option, installed it with `dpkg -i`, and kept the previous `.deb` and UKI for rollback. The built-in driver stops the watchdog during probe. `sudo python3 /usr/lib/erhai-migrate/erhai-uefi kconfig` must print `=y`. The build, check, install and rollback steps are in [WATCHDOG-KERNEL.md](../tools/opd2415/ubuntu-migrate/WATCHDOG-KERNEL.md).
4. **[writes to tablet]** `sudo python3 ./erhai-migrate apply`. It publishes `/boot/erhai -> erhai.a` with `vmlinuz` (uncompressed EFI-stub Image), `dtb`, an empty `initrd.img` and `cmdline` (`root=PARTLABEL=linux_rootfs ...`), moves the DTB's RTC offset cell from SDAM2 0x50 (the Stage 0 mailbox) to 0xbc (`board.toml [rtc] sdam_offset`, shared with macOS), switches `/` in `/etc/fstab` to `UUID=`, installs `boot-switch` with guarded systemd units and kernel and dpkg hooks, and writes `/etc/erhai-migrate/identity.env`. Every changed file is backed up first, and `revert` undoes everything. Copy `identity.env` to the SSD.
5. Restart Ubuntu as above (`sudo reboot bootloader`, then `fastboot boot boot_b.img`) and check `findmnt / /home`.
6. **[writes to tablet]** Rehearsal (required): build a test UKI from the published set with the RTC writers masked (the `ukify build` command in the kit README), boot it once with Wi-Fi off (pick it in rEFInd after `fastboot boot boot_b.img`), and run `sudo python3 ./erhai-migrate verify-sdam`. It must report `ZERO` for 0xbc..0xbf. Then restart into the normal entry the same way, delete the test UKI, and check that `sudo python3 ./erhai-migrate status` says `READY`. See the rehearsal notes below.
7. Final backup, per [UBUNTU-BACKUP.md](../tools/opd2415/ubuntu-migrate/UBUNTU-BACKUP.md) §4: inventory and GPT backup, close applications, then `rootfs.tar.zst` and `home.tar.zst` with `--xattrs --acls --numeric-owner --one-file-system`, `esp.img`, and a `SHA256SUMS` file. The root archive must contain `/boot/erhai*` and `/etc/erhai-migrate/identity.env`.
8. Second copy on the computer (§5): copy the folder from the SSD, then `sha256sum -c SHA256SUMS` and `zstd -t` on both archives. Install only after this copy is verified.

### Lab notes from the Ubuntu migration (2026-12-08)

**`check` before the kernel change.** The first `check` gave `READY to apply` with 0 blockers and two `WIPE` items:
the Gunyah watchdog (fixed by the rebuilt kernel) and `target 0xbc..0xbf is not verified: short read at 0xbc`.

**SDAM2 read through sysfs.** `/sys/bus/nvmem/devices/spmi_sdam1/nvmem` is only 128 bytes, so a read at 0xbc
through that file gets 0 bytes. In `drivers/nvmem/qcom-spmi-sdam.c` the valid window is
`SDAM_MEM_START` (0x40) to 0x40 + size - 1 (0xbf), but `sdam_config.size` is only the size (128). The rehearsal
showed that this does not block the moved cell: the kernel creates `cells/rtc-offset@bc,0`, reads it, and
`rtc-pm8xxx` registers `rtc0`. `verify-sdam` reads through that cell. Writes to 0xbc were not tested before the
install, because the rehearsal masks every RTC writer.

**Rehearsal without network.** The rehearsal boot has Wi-Fi off, so a networked assistant cannot run in it. Put
the checks in one script and save the output to a file, then read the file after the normal reboot:

```sh
cd <kit dir>
{ cat /proc/cmdline; nmcli -t radio wifi
  systemctl is-enabled erhai-rtc-sync.service erhai-rtc-sync.timer systemd-timesyncd.service
  python3 ./erhai-migrate verify-sdam; echo "verify-sdam exit=$?"
  ls -l /sys/class/rtc/; date; dmesg | grep -i -e nvmem -e rtc -e sdam
  python3 ./erhai-migrate status; echo "status exit=$?"
} 2>&1 | sudo tee rehearsal.log        # run the block as root
```

Lab result: `verify-sdam` gave `ZERO` (`00000000` through `cells/rtc-offset@bc,0`), and `status` gave
`READY for the final backup and the wipe: yes`. Expected side effects:
- The masked units show `masked-runtime`.
- The clock starts at 1970. The new offset cell is empty and there is no NTP, so the system time is the raw RTC
  count. On the first networked boot from the published set, NTP sets the time and the kernel writes the offset
  to 0xbc.
- Ubuntu 26.04 has no `hwclock` (exit 127). `ls /sys/class/rtc/` and `dmesg` give the same information.

**rEFInd default.** The lab `refind.conf` has no `default_selection`, so rEFInd starts the last booted entry. After
the rehearsal, boot the normal UKI once before you delete the test UKI. Then the default does not move.

**Partition #15 `userdata` in the final backup.** On the lab tablet, #15 had no file system signature (`blkid` and
`wipefs -n` were empty). Samples of 1 MiB blocks showed incompressible data in some places (0-2 GiB, 6 GiB,
15 GiB, 20 GiB, 32 GiB) and zeros in the rest. This is old Android userdata with device-bound encryption. It cannot
be read or restored, so it was not archived. The finding was written to `NOTES.txt`. Commands (read-only):

```sh
D=/dev/disk/by-partlabel/userdata
sudo wipefs -n $D
for off in 0 1024 4096 16384 65536; do
  echo "MiB $off: $(sudo dd if=$D bs=1M skip=$off count=1 status=none | tr -d '\0' | wc -c) non-zero bytes"
done
```

**Quiesce.** Stop Waydroid before the archives (`waydroid session stop`, then
`sudo systemctl stop waydroid-container`), and close Steam.

**Archive results.** `rootfs.tar.zst` 6.8 GB in about 1 minute, `home.tar.zst` 87.9 GB in about 8 minutes, to a
USB SSD with exFAT. GNU tar exit code 1 means only "file changed as we read it". In the lab it was
`./var/lib/lxcfs` (a FUSE mount point) and `./<user>` (the home directory of the running session). Both are
harmless. `Cannot flistxattr: Operation not supported` warnings are on special files and are also harmless.

**Size of `/home`.** `linux_data` is 174726316032 bytes (approximately 162.7 GiB). Compare it with the used space
of `/home` (`lsblk -b -o NAME,FSUSED`) before the archive. On the lab tablet `/home` used 156.6 GB, so the margin
was only approximately 18 GB.

## Install and recovery

**[writes to tablet]** With slot A active, bootloader fastboot, battery at 80 % or more, and Gate C passed on this bundle:

```sh
python3 tools/install install --serial <SN> --bundle <bundle> --layout linux-macos \
  --work <new private dir> --lab-replace-foreign-gpt \
  --android-backup <dir with boot_a.img, init_boot_a.img, vendor_boot_a.img> --erase-android
```

It backs up the GPT and the boot triplet to `--work/backup/`, parks the RAM installer in `boot_a`, writes the new table (16 GiB `userdata`, 60 GiB `linux_rootfs`, about 163 GiB `linux_data`, then the four macOS partitions), erases `userdata` and `metadata`, flashes the macOS partitions, writes the identity and sensor pack to the ESP, trial-boots the Stage 0 image from RAM, and flashes `boot_a` last with a full read-back.

Timings over usbipd on the lab PC:
- `macos_root`: about 21 GiB in 88 sparse chunks, 1671 s (about 13 MB/s).
- `macos_data`: the sparse image is 56 bytes, but the flash took 304 s, because ABL erases the whole 174 GiB partition. Expect a long silent `Writing 'macos_data'`.

**If it stops midway.** The lab run wrote everything up to the ESP files, then timed out on the first serial command after a fresh RAM boot (`Serial response timed out` in `wait_ram_session`): the USB ACM port enumerated before the tablet's shell read it, so the first command was lost. `wait_ram_session` now sends `echo ready` with a 5 s timeout until one is answered (commit aa13cd2). To finish:

1. Return the tablet to bootloader fastboot: let the RAM installer end its session (900 s without a host command) or send it `reboot-bootloader`. `fastboot getvar current-slot` must print `a`.
2. Run `resume` read-only, with the same bundle and `--work`:

   ```sh
   python3 tools/install resume --serial <SN> --bundle <bundle> --work <same dir>
   ```

   It refuses unless the live GPT equals the saved plan and `sgdisk --verify` finds no problems, prints the table, and returns to fastboot without writing.
3. **[writes to tablet]** The same command with `--erase-android`. It does only the steps not yet recorded. On the lab tablet that was the trial boot from RAM (which returned to the RAM installer) and the `boot_a` flash, verified by a full read-back. Then `fastboot reboot`.

Keep the whole `--work` directory. The general recovery table is in [installation](INSTALL.en.md#power-loss-or-reset-midway).

## Ubuntu restore

After the install, `linux_rootfs` and `linux_data` are empty.

Status on the lab tablet: the root image was built with the script below and its sparse round trip verified on the computer. On 2026-12-08 the sparse image was flashed to `linux_rootfs` (68 chunks, about 20 minutes over usbipd), Ubuntu booted from the UniXNU menu, and `/home` was restored on the tablet from an external SSD with `restore-home-on-tablet.sh` (check mode, then `--format`). The steps below are the procedure that was followed. What the restore must keep is in [RESTORE.md](../tools/opd2415/ubuntu-migrate/RESTORE.md) §1:
- the file system UUIDs and labels from `identity.env` (`/etc/fstab` mounts by `UUID=`; with a wrong UUID `/home`, which is `nofail`, comes up silently empty);
- 4096-byte blocks and only the INCOMPAT features that UniXNU's `Ext4Dxe` reads: no `inline_data`, `encrypt`, `casefold`, `ea_inode` or `meta_bg`;
- a clean file system (Ext4Dxe does not replay a journal);
- `/boot/erhai` with its four files.

**Images without root.** [build-ubuntu-images.sh](../tools/opd2415/build-ubuntu-images.sh) runs on the computer. It checks `SHA256SUMS` and that `identity.env` in the archive equals the saved copy, then builds both images straight from the archives with `mkfs.ext4 -d <archive>.tar.zst`, the identity UUID and label, and `-O ^inline_data,^encrypt,^casefold,^ea_inode,^meta_bg`. It needs e2fsprogs 1.47.1 or later with libarchive (on Ubuntu, `libarchive13t64`).

```sh
mkdir -p <out>
tools/opd2415/build-ubuntu-images.sh <verified backup dir> <out>
e2fsck -fn <out>/linux_rootfs.img
dumpe2fs -h <out>/linux_rootfs.img | grep -E 'UUID|volume name|features|Block size|state'
debugfs -R 'stat /usr/bin/ping' <out>/linux_rootfs.img       # file capabilities survive
debugfs -R 'ls -l /boot/erhai.a' <out>/linux_rootfs.img
img2simg -s <out>/linux_rootfs.img <out>/linux_rootfs.simg
simg2img <out>/linux_rootfs.simg <out>/roundtrip.img && cmp <out>/linux_rootfs.img <out>/roundtrip.img
```

- The script always builds both images. For route 2 below you need only `linux_rootfs.img`: you may stop it once it prints `rootfs built`.
- `mkfs.ext4 -d` carries owners, modes, setuid bits, file capabilities and other xattrs, but **not POSIX ACLs**. On the lab rootfs the journal directory and the tpm2-tss keystore lost theirs. **[writes to tablet]** Run `sudo systemd-tmpfiles --create` after the first boot to re-apply them.
- `img2simg -s` makes a sparse image: the lab root image was about 16 GiB of 60.
- Check the round trip with `simg2img` into a file. It cannot write to a pipe ("lseek failed").

**Route 1: flash both images.** **[writes to tablet]** In bootloader fastboot, with the commands the installer printed:

```sh
fastboot -s <SN> erase linux_rootfs
fastboot -s <SN> -S 256M flash linux_rootfs <out>/linux_rootfs.simg
fastboot -s <SN> erase linux_data
fastboot -s <SN> -S 256M flash linux_data <out>/linux_data.img
```

Do not flash anything else, and do not touch `boot_a`. At about 13 MB/s over usbipd, a `/home` of about 157 GB takes 3.5 hours or more. After the first boot, **[writes to tablet]** run `sudo systemd-tmpfiles --create`.

**Route 2: flash the root, restore `/home` on the tablet** (faster):
1. **[writes to tablet]** Flash only `linux_rootfs`, as in route 1.
2. Boot Ubuntu from the UniXNU menu. `/home` is empty (it is `nofail`). Do not start the desktop: log in on a text console (Ctrl+Alt+F3).
3. Connect the backup SSD and run [restore-home-on-tablet.sh](../tools/opd2415/restore-home-on-tablet.sh) read-only first, then **[writes to tablet]** with `--format`:

   ```sh
   sudo bash restore-home-on-tablet.sh /media/<user>/<ssd>/erhai-ubuntu-final-<date>
   sudo bash restore-home-on-tablet.sh /media/<user>/<ssd>/erhai-ubuntu-final-<date> --format
   ```

   It refuses unless `/` is on `linux_rootfs`, `/home` is not mounted, `identity.env` on the SSD equals the system's, and the target is the partition named `linux_data` with the Linux type and the planned size. Then it formats `linux_data` with `HOME_FS_UUID` and the label, extracts `home.tar.zst` with ACLs and xattrs, runs `e2fsck -fn`, checks the archive's sha256, runs `systemd-tmpfiles --create`, and mounts `/home`.

The kit also describes formatting and extracting both partitions from a Linux shell on the tablet ([RESTORE.md](../tools/opd2415/ubuntu-migrate/RESTORE.md) §4, `tools/restore-partitions.sh`). That path was not used.

After the first boot run the checks in RESTORE.md §6: `/proc/cmdline` has `root=PARTLABEL=linux_rootfs`, `findmnt / /home` shows both partitions, `erhai-uefi status` is OK, `erhai-boot-healthy.service` ran, and `boot-switch list` works.

## Boot path and retry count

The slot attributes are bits 48-54 of each slot partition's GPT attributes: 48-49 priority, 50 active, 51-53 retry count, 54 successful. `sgdisk -i <n> /dev/sde` shows them for `boot_a` and `boot_b`. For example `0x7f` is priority 3, active, retry 7, successful, and `0x37` is priority 3, active, retry 6, not successful. `getvar slot-retry-count` did not always agree with the GPT, so read both.

Nothing on the tablet marks slot A successful. ABL takes one retry from slot A on each normal boot. At zero it may mark slot A unbootable and fall back to slot B, which swaps the type GUIDs again and breaks the LUN0 pins. On the lab tablet, `fastboot boot` followed by `reboot bootloader` did not use up a retry, and Gate B's self-reset into fastboot did not either. Normal reboots of Ubuntu during the migration took slot A from 7 to 4.

- **Before the install**, reach Ubuntu without a normal boot of slot A: from Ubuntu run `sudo reboot bootloader`, then `fastboot -s <SN> boot boot_b.img` (the dump of the old boot chain, here Mu-Silicium, then rEFInd, then Ubuntu). This changes no slot.
- Read `slot-retry-count:a` in fastboot before every normal boot of slot A. Stop at 3 or less and decide first: keep the reboots to a minimum, or set the retry count or successful bit with `sgdisk -A` on `boot_a` as the slot-B runbook does for `boot_b` (not tried on slot A).
- The install rewrote the attributes: after it, `slot-retry-count:a` read 7 again.
- After the install, `boot_a` holds Stage 0 and the UniXNU menu starts macOS or Ubuntu. Hold a Volume key at power-on for the menu; `Fastboot` is its last entry. Whether normal boots of the installed slot A keep using up retries was not established; keep reading the count.

## Known issues

These issues are from 0.6.3. The stylus, the window drags and the fast charging operate differently on 0.17.0. Refer to the [README](../README.md#status).

- **The stylus gives no input under macOS on OPD2415**, and dragging windows runs at about 40 fps. See [OPD2415-DIAGNOSTICS.md](OPD2415-DIAGNOSTICS.md). Bluetooth works on 0.6.3.
- **POSIX ACLs after a root image built with `mkfs.ext4 -d`**: lost (journal directory, tpm2-tss keystore) until `sudo systemd-tmpfiles --create` runs. `restore-home-on-tablet.sh` runs it; on route 1 run it yourself after the first boot.
- **Fast charging is off.** `stock_variant = "unknown"`, so `limits::forProject()` in `drivers/soc/power/ChargeLimits.h` returns no profile for project 24976. There is no pump session (no SUPERVOOC, no PPS); the buck charger still charges. Change it only after the stock overlay family and the gauge qualification are confirmed on the tablet ([PORT-OPD2415.md](../PORT-OPD2415.md#charging-limits)).
- **The lab flags fit one tablet.** `LAB_FOREIGN_GPT` and the LUN0 pins are the lab tablet's measured values. Check yours read-only before relying on them.
- **No automatic kernel fallback for Ubuntu under UniXNU.** If a newly published kernel does not boot, run `sudo /usr/lib/erhai-migrate/erhai-uefi rollback` from a running Ubuntu; macOS cannot write ext4 (kit README, Risks).
