#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Restore /home onto linux_data FROM INSIDE the restored Ubuntu, reading home.tar.zst from the backup SSD.
# Run it yourself, on the tablet, as root, from a text console (Ctrl+Alt+F3), with /home NOT mounted:
#
#   sudo bash restore-home-on-tablet.sh /mnt/ssd/erhai-ubuntu-final-YYYYMMDD          # checks only, writes nothing
#   sudo bash restore-home-on-tablet.sh /mnt/ssd/erhai-ubuntu-final-YYYYMMDD --format # checks, then mkfs + extract
#
# It formats ONLY the partition named linux_data (Linux type, 174726316032 bytes) and refuses anything else.
#
# OPD2415 LAB TOOLING (OnePlus Pad 3), not part of the install path. See docs/OPD2415-PORT.en.md.
# It is the faster alternative to flashing a 163 GiB linux_data image over USB: flash only linux_rootfs, boot the
# restored Ubuntu from the UniXNU menu, then run this. WRITES TO THE TABLET only with --format: mkfs.ext4 on
# linux_data, the extraction into it, and systemd-tmpfiles --create (re-applies the ACLs that mkfs.ext4 -d
# dropped from the rootfs). Without --format every step is a read-only check.
set -euo pipefail

B=${1:?usage: restore-home-on-tablet.sh BACKUP_DIR [--format]}
MODE=${2:-check}
DEV=/dev/disk/by-partlabel/linux_data
LINUX_TYPE=0fc63daf-8483-4772-8e79-3d69d8477de4
HOME_SIZE=174726316032
MNT=/mnt/erhai-home
die() { echo "restore-home: $*" >&2; exit 1; }

[ "$(id -u)" = 0 ] || die "run with sudo"
case "$MODE" in check|--format) ;; *) die "unknown option $MODE" ;; esac

# 1. we are the restored system on linux_rootfs, and /home is not mounted
[ "$(findmnt -no PARTLABEL /)" = linux_rootfs ] || die "/ is not on linux_rootfs (findmnt says: $(findmnt -no SOURCE /))"
findmnt -n /home >/dev/null && die "/home is mounted; log in on a text console as your user and do not start the desktop"
. /etc/erhai-migrate/identity.env
[ -n "${HOME_FS_UUID:-}" ] || die "/etc/erhai-migrate/identity.env has no HOME_FS_UUID"
grep -Eq "^UUID=$HOME_FS_UUID[[:space:]]+/home[[:space:]]" /etc/fstab || die "/etc/fstab does not mount /home by UUID=$HOME_FS_UUID"

# 2. the backup on the SSD
[ -f "$B/home.tar.zst" ] && [ -f "$B/SHA256SUMS" ] && [ -f "$B/identity.env" ] || die "$B lacks home.tar.zst, SHA256SUMS or identity.env"
cmp -s "$B/identity.env" /etc/erhai-migrate/identity.env || die "$B/identity.env differs from this system's identity.env"
want=$(awk '$2=="home.tar.zst"{print $1}' "$B/SHA256SUMS")
[ -n "$want" ] || die "SHA256SUMS has no home.tar.zst line"

# 3. the target partition
real=$(readlink -f "$DEV") || die "$DEV does not exist"
[ -b "$real" ] || die "$real is not a block device"
[ "$(lsblk -dno PARTLABEL "$real")" = linux_data ] || die "$real is not named linux_data"
[ "$(lsblk -dno PARTTYPE "$real" | tr A-F a-f)" = "$LINUX_TYPE" ] || die "$real does not have the Linux partition type"
[ "$(blockdev --getsize64 "$real")" = "$HOME_SIZE" ] || die "$real is not $HOME_SIZE bytes"
findmnt -rn -S "$real" >/dev/null && die "$real is mounted"
echo "restore-home: target $real (linux_data, $HOME_SIZE bytes) gets UUID=$HOME_FS_UUID LABEL=${HOME_FS_LABEL:-<none>}"
echo "restore-home: source $B/home.tar.zst ($(du -h "$B/home.tar.zst" | cut -f1)), expected sha256 ${want:0:16}..."
if [ "$MODE" != --format ]; then echo "restore-home: all checks passed; nothing written (add --format)"; exit 0; fi

# 4. format and extract (zstd verifies its frame checksums while it decompresses).
mkfs.ext4 -F -b 4096 -U "$HOME_FS_UUID" ${HOME_FS_LABEL:+-L "$HOME_FS_LABEL"} "$real"
mkdir -p "$MNT"; mount "$real" "$MNT"
trap 'umount "$MNT" 2>/dev/null || :' EXIT
echo "restore-home: extracting (progress below; this takes a while)"
zstd -dc --progress "$B/home.tar.zst" < /dev/null | tar --xattrs --xattrs-include='*' --acls --numeric-owner -xpf - -C "$MNT" \
	|| die "extract failed"
sync
ls -la "$MNT"
umount "$MNT"; trap - EXIT
e2fsck -fn "$real" || die "e2fsck reports problems on $real"

# 5. hash check of the archive that was read (second read of the SSD, can be skipped with Ctrl+C: zstd checks frames)
echo "restore-home: checking home.tar.zst sha256 (Ctrl+C to skip; extraction already verified zstd checksums)"
have=$(sha256sum "$B/home.tar.zst" | cut -d' ' -f1) || true
[ -z "$have" ] || [ "$have" = "$want" ] || die "home.tar.zst sha256 differs from SHA256SUMS"

# 6. ACLs the PC-built rootfs image could not carry (journal, tpm2-tss keystore): tmpfiles re-applies them
systemd-tmpfiles --create || echo "restore-home: systemd-tmpfiles reported warnings (check them, usually harmless)"
mount /home && findmnt /home
echo "restore-home: done. Reboot (sudo reboot) and pick Ubuntu in the UniXNU menu."
