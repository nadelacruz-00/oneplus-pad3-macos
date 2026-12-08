<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
# Restore Ubuntu onto `linux_rootfs` / `linux_data` (after the macOS install)

**Every step below is a future step, and each one needs your explicit OK when you get there [NEEDS USER OK].**
Nothing here runs automatically. Steps marked [T] write to the tablet. Steps
marked [W] use `sudo` on the WSL build PC.

This file lists what the restore must preserve so that the rootfs prepared by `erhai-migrate apply`
boots from the UniXNU menu. It also gives the exact commands.

## 1. What must be preserved, and why

| Requirement | Why | Source |
|---|---|---|
| The partition is named exactly `linux_rootfs` and has the Linux type GUID `0FC63DAF-8483-4772-8E79-3D69D8477DE4` | The UFS loader exposes only that partition to UniXNU. The installer creates it that way. | `firmware/ufs-loader/EspVolume.c:116-131`, `tools/installer/layout.py:20,26,29,232-233` |
| The kernel `root=` is `PARTLABEL=linux_rootfs` | There is no initramfs, so the kernel resolves `root=` itself. It accepts `PARTLABEL=` and `PARTUUID=`, not a filesystem `UUID=`. | `/boot/erhai/cmdline` (written by the kit), today's UKI `.cmdline` |
| **The filesystem UUID of the new `/` equals `ROOT_FS_UUID`** | `/etc/fstab` mounts `/` with `UUID=<ROOT_FS_UUID>` (remount, fsck and growfs use it). | `etc/erhai-migrate/identity.env` |
| **The filesystem UUID of the new `/home` equals `HOME_FS_UUID`** (the `/home` UUID that `identity.env` records) | `/etc/fstab` mounts `/home` with `UUID=` and `nofail`. With a wrong UUID, Ubuntu boots with an **empty /home** and gives no error. | same |
| Filesystem label `ROOT_FS_LABEL` (`ubuntu` on themojoman images) | This is cosmetic only (it sets the rEFInd icon), but it costs nothing to keep. | themojoman postinst comment |
| INCOMPAT features only from `64bit dirdata flex_bg filetype extent large_dir mmp recover metadata_csum_seed` | `Ext4Dxe.efi` refuses anything else: `inline_data`, `encrypt`, `casefold`, `ea_inode`, `meta_bg`, `journal_dev`, `compression`. Unknown RO_COMPAT features only make it read-only, which is fine. | edk2-platforms `Features/Ext4Pkg/Ext4Dxe/Superblock.c:17-21,208-238` |
| A 4096-byte block size and the default 32768 blocks per group | Ext4Dxe requires `s_blocks_per_group == 8 * block size`. | `Superblock.c:257-260` |
| A clean unmount after extraction (no `needs_recovery`) | Ext4Dxe does not replay the journal. Files that sit only in the journal are invisible to UniXNU. | `Superblock.c:217-220`, `stage-uefi-linux:111-124` |
| `/boot/erhai -> erhai.a` (or `erhai.b`) with `vmlinuz initrd.img dtb cmdline` inside | UniXNU lists Ubuntu only when all four files exist. | `boot/menu/config.py:36,50-53`, `BootHandoff.h:318-320` |
| The tar keeps owners, modes, ACLs and xattrs | This keeps the system byte-faithful (file capabilities, ACLs on /var/log/journal). | `UBUNTU-BACKUP.md` §4.3 flags |

The sizes come from the Gate C plan (`gate-c-2.log:55-56`): `linux_rootfs` is **64424509440** bytes and
`linux_data` is **174726316032** bytes. The images must not be larger than that.

## 2. Inputs

- The **final** backup taken *after* `erhai-migrate apply` and a successful reboot through rEFInd
  (`UBUNTU-BACKUP.md` §4.3): `rootfs.tar.zst` and `home.tar.zst`, plus `SHA256SUMS`.
- `identity.env`. `apply` prints it and writes it into the rootfs at `/etc/erhai-migrate/identity.env`.
  Keep a separate copy next to the archives as well.

```sh
B=~/erhai-ubuntu-final-YYYYMMDD                     # the verified WSL copy (UBUNTU-BACKUP.md §5)
cd "$B" && sha256sum -c SHA256SUMS
zstd -dc "$B/rootfs.tar.zst" | tar -xOf - ./etc/erhai-migrate/identity.env > /tmp/identity.env
cmp /tmp/identity.env "$B/identity.env"             # the copy you saved must match the one in the archive
cat /tmp/identity.env
. /tmp/identity.env                                  # sets ROOT_FS_UUID, ROOT_FS_LABEL, HOME_FS_UUID, ...
zstd -dc "$B/rootfs.tar.zst" | tar -tvf - ./boot/erhai ./boot/erhai.a/ 2>/dev/null   # symlink + 4 files
```

If `./etc/erhai-migrate/identity.env` is not in `rootfs.tar.zst`, the archive was made before
`apply`. Stop and take the backup again.

## 3. Method A (the port's own path): build images on WSL, then flash them with fastboot

After the install, the installer prints `fastboot erase` and `fastboot -S 256M flash` commands for
`linux_rootfs` and `linux_data` (`tools/installer/main.py:789-795`, `docs/INSTALL.en.md:100`).
Use the images built below with those commands.

### 3.1 [W] Root filesystem image [NEEDS USER OK: sudo on WSL]

```sh
set -eu
W=~/erhai-restore; mkdir -p "$W/mnt"
. /tmp/identity.env
rm -f "$W/linux_rootfs.img"; truncate -s 64424509440 "$W/linux_rootfs.img"
mkfs.ext4 -F -b 4096 -U "$ROOT_FS_UUID" ${ROOT_FS_LABEL:+-L "$ROOT_FS_LABEL"} \
  -O ^inline_data,^encrypt,^casefold,^ea_inode,^meta_bg "$W/linux_rootfs.img"
sudo mount -o loop "$W/linux_rootfs.img" "$W/mnt"
zstd -dc "$B/rootfs.tar.zst" | sudo tar --xattrs --xattrs-include='*' --acls --numeric-owner -xpf - -C "$W/mnt"
sudo mkdir -p "$W/mnt/proc" "$W/mnt/sys" "$W/mnt/dev" "$W/mnt/run" "$W/mnt/home" "$W/mnt/tmp"
sudo chmod 1777 "$W/mnt/tmp"
# checks before unmounting
readlink "$W/mnt/boot/erhai"                               # erhai.a or erhai.b
ls -l "$W/mnt/boot/erhai/"                                 # vmlinuz initrd.img dtb cmdline
cat "$W/mnt/boot/erhai/cmdline"                            # root=PARTLABEL=linux_rootfs ...
grep -E "^UUID=$ROOT_FS_UUID / |^UUID=$HOME_FS_UUID /home " "$W/mnt/etc/fstab"
sudo sync; sudo umount "$W/mnt"
e2fsck -fn "$W/linux_rootfs.img"
dumpe2fs -h "$W/linux_rootfs.img" 2>/dev/null | grep -E 'UUID|volume name|features|Block size|Blocks per group|state'
#   Filesystem UUID = $ROOT_FS_UUID, state "clean", no needs_recovery, no inline_data/encrypt/casefold/ea_inode/meta_bg
img2simg "$W/linux_rootfs.img" "$W/linux_rootfs.simg"     # optional: smaller transfer (android-sdk-libsparse-utils)
```

### 3.2 [W] /home image [NEEDS USER OK: sudo on WSL]

```sh
rm -f "$W/linux_data.img"; truncate -s 174726316032 "$W/linux_data.img"
mkfs.ext4 -F -b 4096 -U "$HOME_FS_UUID" ${HOME_FS_LABEL:+-L "$HOME_FS_LABEL"} "$W/linux_data.img"
sudo mount -o loop "$W/linux_data.img" "$W/mnt"
zstd -dc "$B/home.tar.zst" | sudo tar --xattrs --xattrs-include='*' --acls --numeric-owner -xpf - -C "$W/mnt"
ls -la "$W/mnt"                                            # your user directories, owned by the right uids
sudo sync; sudo umount "$W/mnt"
e2fsck -fn "$W/linux_data.img"
dumpe2fs -h "$W/linux_data.img" 2>/dev/null | grep -E 'Filesystem UUID|state'     # = $HOME_FS_UUID, clean
img2simg "$W/linux_data.img" "$W/linux_data.simg"         # optional
```

UniXNU never reads `linux_data`, so the Ext4Dxe feature limits do not apply to it. The UUID still must match.

### 3.3 [T] Flash [NEEDS USER OK: tablet write]

Use the commands the installer printed. They have this form, with your serial number:

```sh
fastboot -s <SN> erase linux_rootfs
fastboot -s <SN> -S 256M flash linux_rootfs "$W/linux_rootfs.simg"   # or .img
fastboot -s <SN> erase linux_data
fastboot -s <SN> -S 256M flash linux_data "$W/linux_data.simg"
```

Do not flash anything else, and do not touch `boot_a`.

## 4. Method B (alternative): format and extract on the tablet

Use this only if a Linux shell on the tablet can see `/dev/disk/by-partlabel/linux_rootfs` and has
`mkfs.ext4` (e2fsprogs ≥ 1.47), `tar`, `zstd` and the SSD. Whether the RAM installer offers that is not
established. [NEEDS USER OK: tablet write]

```sh
. ./identity.env
test "$(lsblk -dno PARTLABEL,PARTTYPE /dev/disk/by-partlabel/linux_rootfs | tr A-F a-f)" = \
     "linux_rootfs 0fc63daf-8483-4772-8e79-3d69d8477de4"
mkfs.ext4 -F -b 4096 -U "$ROOT_FS_UUID" ${ROOT_FS_LABEL:+-L "$ROOT_FS_LABEL"} \
  -O ^inline_data,^encrypt,^casefold,^ea_inode,^meta_bg /dev/disk/by-partlabel/linux_rootfs
mount /dev/disk/by-partlabel/linux_rootfs /mnt
zstd -dc rootfs.tar.zst | tar --xattrs --xattrs-include='*' --acls --numeric-owner -xpf - -C /mnt
sync; umount /mnt; e2fsck -fn /dev/disk/by-partlabel/linux_rootfs
mkfs.ext4 -F -b 4096 -U "$HOME_FS_UUID" ${HOME_FS_LABEL:+-L "$HOME_FS_LABEL"} /dev/disk/by-partlabel/linux_data
mount /dev/disk/by-partlabel/linux_data /mnt
zstd -dc home.tar.zst | tar --xattrs --xattrs-include='*' --acls --numeric-owner -xpf - -C /mnt
sync; umount /mnt; e2fsck -fn /dev/disk/by-partlabel/linux_data
```

## 5. If a UUID was not preserved

The fix must be made before the first boot. With the filesystem unmounted, set the UUID afterwards with
`tune2fs -U "$ROOT_FS_UUID" <image or partition>` (on a `metadata_csum` filesystem without
`metadata_csum_seed` this rewrites every checksum, so run `e2fsck -f` first). Another way is to change the
two `UUID=` lines in the restored `/etc/fstab`. `mkfs.ext4 -U` is the method to plan for.

## 6. First boot through UniXNU: what to check

1. The UniXNU menu lists **Ubuntu**, which means all four `/boot/erhai` files were found. Pick it.
2. In Ubuntu:
   ```sh
   cat /proc/cmdline                      # root=PARTLABEL=linux_rootfs ...
   findmnt / /home                        # / on linux_rootfs, /home on linux_data
   ls /proc/device-tree/chosen/erhai,installed-os
   /usr/lib/erhai-migrate/erhai-uefi status     # OK lines, rtc-offset cell reg <0xbc 4>
   systemctl status erhai-boot-healthy.service  # ran (condition met), clear-attempts succeeded
   systemctl status erhai-rtc-sync.service      # not skipped
   boot-switch list
   ```
3. After 1 hour of uptime (PLAN.md verification), SDAM2 0x50..0x57 must still hold Stage 0 values only, and
   the RTC must still be correct. Use `sudo boot-switch` (the port's tool) to dump the mailbox. Do not write
   SDAM by hand.
4. The clock can be wrong until NTP syncs on the first Ubuntu boot, if macOS has not stored an offset at
   0xbc yet. `erhai-rtc-sync` then stores it, and macOS and Ubuntu share it from then on.

Rollback: UniXNU has no automatic entry for the previous kernel set. From a running Ubuntu,
`sudo /usr/lib/erhai-migrate/erhai-uefi rollback` points `/boot/erhai` at the kept set. It does an atomic
flip and an ext4 checkpoint, and it holds that set until `erhai-uefi publish --force`. This works only while
the `/usr/lib/modules/<kver>` of that set is still installed. If Ubuntu itself does not boot, nothing on the
tablet can flip the link (macOS cannot write ext4). See README.md, risks.
