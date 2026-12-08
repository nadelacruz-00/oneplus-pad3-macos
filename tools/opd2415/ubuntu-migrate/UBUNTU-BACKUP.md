<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
# Back up the tablet's Ubuntu before the macOS install

> OPD2415 lab record (2026-12-08). The sizes, LBAs, GUIDs and paths below are the lab tablet's and the lab PC's;
> read your own before you rely on any of them. Overview: [OPD2415-PORT.en.md](../../../docs/OPD2415-PORT.en.md).

This is a read-only procedure. It copies the Ubuntu partitions off the tablet before
`tools/install install --lab-replace-foreign-gpt --erase-android` deletes them. None of these commands writes to
#15–18 or to the GPT. Their output goes to the external SSD and to the WSL disk. A running Ubuntu still writes to its
own root and `/home` as usual (logs, caches). `mkdir /mnt/ud15` adds a directory to `/`. The read-only mounts use
`ro,noload` so that ext4 does not replay its journal.

**You run every tablet step yourself.**

## 1. What the install deletes

The current GPT is in `gate-c-gpt15.log` and on the SSD at `erhai-macos-port-backup-2026-12-07/gpt/sda.txt`
(sha256 in your backup). Its binary `sda.gpt` is the file that matches `SHA256SUMS.partitions`.
The disk GUID is `0CD87600-B273-2A38-8DAE-761E65F64B53`.

| # | Name | First LBA | Last LBA | Bytes | GiB | Type | Unique GUID |
|---|---|---|---|---|---|---|---|
| 15 | userdata | 3228634 | 36783064 | 137438949376 | 128.00 | Linux `0FC63DAF-…7DE4` | `69D6B7F1-5625-41AF-93A5-FA5C5FC28DEE` |
| 16 | esp | 36783072 | 36859871 | 314572800 | 0.29 | EFI `C12A7328-…C93B` | `691CDE25-8B26-4814-BD86-B6ECCAA9BEA1` |
| 17 | linux | 36859872 | 53637087 | 68719476736 | 64.00 | Linux `0FC63DAF-…7DE4` | `33872802-5C96-44F0-99D7-69548C9157ED` |
| 18 | data | 53637088 | 124196858 | 289012822016 | 269.16 | Linux `0FC63DAF-…7DE4` | `987F3AE6-7BFA-455D-B5CC-3AB13ECB5943` |
| | **total** | | | **495485820928** | **461.46** | | |

The new table from the Gate C plan (`gate-c-2.log:53-56`, layout `linux-macos`) has these partitions:

- userdata: 16 GiB, Android-typed. It keeps unique GUID `69D6B7F1-…`.
- `linux_rootfs`: 64424509440 B (60.00 GiB).
- `linux_data`: 174726316032 B (162.73 GiB).
- macOS partitions after those.

**Raw images cannot be flashed back as they are.** `linux` is 64 GiB, but `linux_rootfs` is 60 GiB. `data` is
269 GiB, but `linux_data` is about 163 GiB. Make the backup at file level, with tar archives that keep owners,
permissions, ACLs and xattrs. Raw images are optional. They are useful only to put back the exact Ubuntu table, for
example after `restore-android --lab-replace-foreign-gpt`, which restores that GPT as table entries only.

Usage recorded in `PLAN.md:25`: `/` was 18 GB, which fits in 60 GiB. `/home` was 109 GB, which fits in
about 162 GiB.

## 2. What is already backed up

The backup on the SSD at `D:\erhai-macos-port-backup-2026-12-07\` is from 2026-12-07. In WSL this folder is
`/mnt/d/…`.

| File | Bytes | sha256 | Covers |
|---|---|---|---|
| `rootfs.tar.zst` | 6734918325 | (`SHA256SUMS.archives`) | `/` (presumably #17 `linux`) |
| `home.tar.zst` | 63606256303 | (`SHA256SUMS.archives`) | `/home` (presumably #18 `data`) |
| `partitions/esp.img` | 314572800 | (rechecked today) | #16 `esp`, raw |
| `gpt/sda.gpt`, `gpt/sda.txt` | 5632, 1994 | see above | GPT of `/dev/sda` |

The mapping of `/` and `/home` to #17 and #18 is inferred from the partition names. Step 4.1 confirms it with
`findmnt`.

This backup has three gaps:

1. **#15 `userdata` (128 GiB, Linux-typed) was never archived.** No file covers it. Find out what it holds (step 4.1).
2. The archives come from before Phase 4 of `PLAN.md` (RTC cell move, UKI `root=PARTLABEL=linux_rootfs`, fstab,
   boot-switch). Take a final backup after Phase 4 (`PLAN.md:105`). The Ubuntu that gets restored must be that one.
3. `rootfs.tar.log` and `home.tar.log` show `file changed as we read it` warnings and `Cannot flistxattr` warnings.
   The archives were made from a running system. Read the new logs (step 4.4).

## 3. Free space and where the backup fits

These values were measured today with `df -B1` and `Get-Volume`.

| Location | Filesystem | Size | Free | Fits raw #15–18 (461.46 GiB)? |
|---|---|---|---|---|
| `/mnt/d` (SSD, label `ExternalSSD`) | **exFAT** (9p/drvfs in WSL) | 2000125165568 B | 696551342080 B (648.71 GiB) | yes, leaves about 187 GiB |
| `~` (WSL ext4 `/dev/sdd`) | ext4 | 1007 GiB | 898463514624 B (836.76 GiB) | yes |

- exFAT has no Unix owners, modes or xattrs, so store **tar or image files only**. Do not store an rsync tree. exFAT
  has no 4 GiB file limit, so you do not need to split files. A 63.6 GB `home.tar.zst` is already on the SSD.
- File-level archives need far less space than raw images. Last time they took about 65.5 GiB compressed.
- Keep two copies, as `PLAN.md` step 0 asks: one on the SSD and one in WSL `~`.

## 4. Procedure (on the tablet, in Ubuntu)

Preconditions: Ubuntu is running on the tablet. The SSD is connected to the tablet. You have a root shell.

Getting from bootloader fastboot back into Ubuntu is a tablet command. Run it yourself, with whatever boots your
Ubuntu today. Do **not** change the active slot.

```sh
DST=/media/$USER/ExternalSSD/erhai-ubuntu-final-$(date +%Y%m%d)    # adjust to the SSD mount point
sudo mkdir -p "$DST"
```

### 4.1 Inventory (read-only)

```sh
lsblk -b -o NAME,PARTLABEL,PARTUUID,FSTYPE,LABEL,UUID,SIZE,FSUSED,MOUNTPOINTS /dev/sda | tee "$DST/lsblk.txt"
findmnt -o TARGET,SOURCE,FSTYPE,OPTIONS | tee "$DST/findmnt.txt"
df -B1 -T | tee "$DST/df.txt"
sudo blkid /dev/disk/by-partlabel/userdata /dev/disk/by-partlabel/esp \
           /dev/disk/by-partlabel/linux /dev/disk/by-partlabel/data | tee "$DST/blkid.txt"
sudo sgdisk -p /dev/sda > "$DST/sda.txt"; for n in 15 16 17 18; do sudo sgdisk -i $n /dev/sda; done >> "$DST/sda.txt"
sudo sgdisk --backup="$DST/sda.gpt" /dev/sda    # reads /dev/sda and writes only the file on the SSD
```

`lsblk.txt` shows whether #15 `userdata` holds a filesystem, and what it is. If it is not mounted, mount it
read-only to look inside:

```sh
sudo mkdir -p /mnt/ud15 && sudo mount -o ro,noload /dev/disk/by-partlabel/userdata /mnt/ud15 && sudo du -sxh /mnt/ud15
```

Then pick one case:

- **No filesystem, or an empty one:** write that down in `$DST/NOTES.txt` and skip it.
- **It holds data:** archive it in step 4.3.

### 4.2 Quiesce

Close applications. Stop services that write to `/home`, such as waydroid, Steam or snaps. Under heavy writes a tar
of a live system is only crash-consistent.

### 4.3 File-level archives (the restorable form)

```sh
cd /
sudo tar --xattrs --xattrs-include='*' --acls --numeric-owner --one-file-system -C / -cpf - . 2> "$DST/rootfs.tar.log" \
  | zstd -T0 -3 -o "$DST/rootfs.tar.zst"
sudo tar --xattrs --xattrs-include='*' --acls --numeric-owner --one-file-system -C /home -cpf - . 2> "$DST/home.tar.log" \
  | zstd -T0 -3 -o "$DST/home.tar.zst"
# only if 4.1 found data on #15:
sudo tar --xattrs --xattrs-include='*' --acls --numeric-owner -C /mnt/ud15 -cpf - . 2> "$DST/userdata15.tar.log" \
  | zstd -T0 -3 -o "$DST/userdata15.tar.zst"
# #16 esp is 300 MiB: keep it raw (reads only)
sudo dd if=/dev/disk/by-partlabel/esp of="$DST/esp.img" bs=4M status=progress
```

If `/home` is not the mount point of #18 `data`, use the mount point that `findmnt.txt` shows for `data`. Do the same
for every other mount of #15–18.

### 4.4 Check

```sh
cd "$DST" && sha256sum *.zst *.img *.gpt *.txt > SHA256SUMS && zstd -t *.zst
for f in *.tar.zst; do echo "$f $(zstd -dc "$f" | tar -tf - | wc -l)"; done
grep -v -e 'socket ignored' *.tar.log    # anything left over needs a look
umount /mnt/ud15 2>/dev/null; sync
```

### 4.5 Optional raw images (only for putting back the exact Ubuntu table)

A raw image is consistent only if the filesystem is not mounted read-write. Make these from TWRP, or with #15–18
unmounted or remounted read-only. Each one is as large as its partition, and zstd only shrinks blocks that are zero
or repetitive.

| Partition | Raw size |
|---|---|
| #15 userdata | 128 GiB |
| #17 linux | 64 GiB |
| #18 data | 269.16 GiB |

```sh
sudo dd if=/dev/disk/by-partlabel/linux bs=4M status=progress | zstd -T0 -3 -o "$DST/linux.img.zst"
```

For ext4, `e2image -ra` or `e2image -Qa` copies only the used blocks, but it also needs the filesystem unmounted.

## 5. Second copy and check in WSL

Run this after the SSD is back on the PC (`D:`):

```sh
SRC=/mnt/d/erhai-ubuntu-final-YYYYMMDD; DST=~/erhai-ubuntu-final-YYYYMMDD
mkdir -p "$DST" && cp -v "$SRC"/* "$DST"/ && (cd "$DST" && sha256sum -c SHA256SUMS)
```

## 6. Before running the install

- `--erase-android` with `--lab-replace-foreign-gpt` refuses to run without `--android-backup`. A third-party GPT
  does not prove that the current triplet is stock Android. The on-device `init_boot_a` does not match OTA 16.0.1.302:
  `evidence/slot-a.md:4` shows dump sha256 `ea58e2a6…` against OTA `8ba21f02…`. The cause is unknown. Supply `boot_a.img`,
  `init_boot_a.img` and `vendor_boot_a.img` from the 16.0.1.302 OTA (`boot`, `init_boot` and `vendor_boot`). Their
  sizes, 100663296, 8388608 and 100663296, match the partitions (`evidence/slot-a.md:3-5`).
- A real install still needs **active slot A** (`tools/installer/main.py`, `connect()`), and slot A is not aligned
  yet. The flag does not bypass the slot check. Until slot A is aligned, only the read-only plan
  (`install --lab-replace-foreign-gpt --lab-preview-slot-b`, without `--erase-android`) can run.
- The installer's own `--work/backup/` saves `gpt.bin`, `table.txt` (this Ubuntu GPT, recorded as `lab_foreign_gpt`)
  and the boot triplet. It does **not** save any Ubuntu files. This document covers those.
- `--lab-replace-foreign-gpt` accepts only the GPT recorded in `gate-c-gpt15.log` (`layout.LAB_FOREIGN_GPT`:
  disk GUID `0CD87600-…` and #15-18 with their exact LBAs, names, types, unique GUIDs and flags). If Ubuntu has
  repartitioned the disk since then, the installer refuses. Re-read the table read-only, review it, and only then
  update the constant.
- `restore-android --lab-replace-foreign-gpt` refuses to run over the live Ubuntu GPT unless a restore of that same
  saved GPT stopped after its GPT load. The marker `--work/backup/lab-foreign-restore-in-progress` records that.
  So it never erases #15 after an install that stopped before its GPT write. In that case nothing after #14 was
  deleted. Flash `--work/backup/current/boot_a.img` back to `boot_a` instead.
