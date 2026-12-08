#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause-Patent
# RESTORE.md Method B: format linux_rootfs / linux_data and extract the final backup ON THE TABLET.
# [NEEDS USER OK: tablet write] -- a future step, after the macOS install. Run it yourself.
#
#   restore-partitions.sh BACKUP_DIR            checks only (read-only), prints what it would do
#   restore-partitions.sh BACKUP_DIR --format   checks, then mkfs + extract both partitions
#
# BACKUP_DIR holds rootfs.tar.zst, home.tar.zst, identity.env and SHA256SUMS (UBUNTU-BACKUP.md section 4).
# Every check runs for BOTH partitions before the first mkfs. Any failed check stops the script.
set -eu

DEVDIR=${ERHAI_RESTORE_DEVDIR:-/dev/disk/by-partlabel}   # override for the offline tests only
LINUX_TYPE=0fc63daf-8483-4772-8e79-3d69d8477de4
ROOT_SIZE=64424509440                                    # Gate C plan (gate-c-2.log:55-56)
HOME_SIZE=174726316032

die() { echo "restore-partitions: $*" >&2; exit 1; }

[ $# -ge 1 ] || die "usage: restore-partitions.sh BACKUP_DIR [--format]"
B=$1
MODE=${2:-check}
case "$MODE" in check|--format) ;; *) die "unknown option $MODE" ;; esac

is_block() {
	if [ "${ERHAI_RESTORE_FAKE_BLOCK:-}" = 1 ]; then test -e "$1"; else test -b "$1"; fi
}

# check_part LABEL SIZE -> prints the resolved device
check_part() {
	dev="$DEVDIR/$1"
	is_block "$dev" || die "$dev is not a block device"
	real=$(readlink -f "$dev") || die "cannot resolve $dev"
	label=$(lsblk -dno PARTLABEL "$real") || die "lsblk PARTLABEL $real failed"
	ptype=$(lsblk -dno PARTTYPE "$real" | tr 'A-F' 'a-f') || die "lsblk PARTTYPE $real failed"
	[ "$label" = "$1" ] || die "$real: partition name '$label', expected '$1'"
	[ "$ptype" = "$LINUX_TYPE" ] || die "$real: partition type '$ptype', expected the Linux type $LINUX_TYPE"
	size=$(blockdev --getsize64 "$real") || die "blockdev --getsize64 $real failed"
	[ "$size" = "$2" ] || die "$real: $size bytes, expected $2 (the installer's linux-macos layout)"
	if findmnt -rn -S "$real" >/dev/null 2>&1; then die "$real is mounted"; fi
	echo "$real"
}

uuid_ok() { printf '%s\n' "$1" | grep -Eq '^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$'; }

# 1. the backup
for f in rootfs.tar.zst home.tar.zst identity.env SHA256SUMS; do
	[ -f "$B/$f" ] || die "$B/$f missing"
done
(cd "$B" && sha256sum -c --quiet SHA256SUMS) || die "SHA256SUMS does not verify in $B"
zstd -tq "$B/rootfs.tar.zst" || die "$B/rootfs.tar.zst: zstd stream is damaged"
zstd -tq "$B/home.tar.zst" || die "$B/home.tar.zst: zstd stream is damaged"
TMPD=$(mktemp -d) || die "mktemp failed"
trap 'rm -rf "$TMPD"' EXIT
zstd -dcq "$B/rootfs.tar.zst" | tar -xOf - ./etc/erhai-migrate/identity.env > "$TMPD/identity.env" \
	|| die "rootfs.tar.zst has no ./etc/erhai-migrate/identity.env: taken before erhai-migrate apply"
cmp -s "$TMPD/identity.env" "$B/identity.env" || die "$B/identity.env differs from the copy inside rootfs.tar.zst"
ROOT_FS_UUID='' ROOT_FS_LABEL='' HOME_FS_UUID='' HOME_FS_LABEL=''
# shellcheck disable=SC1091
. "$TMPD/identity.env"
uuid_ok "$ROOT_FS_UUID" || die "identity.env: ROOT_FS_UUID '$ROOT_FS_UUID' is not a filesystem UUID"
uuid_ok "$HOME_FS_UUID" || die "identity.env: HOME_FS_UUID '$HOME_FS_UUID' is not a filesystem UUID"
listing=$(zstd -dcq "$B/rootfs.tar.zst" | tar -tf - ./boot/erhai ./boot/erhai.a ./boot/erhai.b 2>/dev/null || :)
printf '%s\n' "$listing" | grep -q '^\./boot/erhai$' || die "rootfs.tar.zst has no ./boot/erhai (taken before apply?)"

# 2. both partitions, before anything is written
ROOT_DEV=$(check_part linux_rootfs "$ROOT_SIZE")
HOME_DEV=$(check_part linux_data "$HOME_SIZE")
echo "restore-partitions: linux_rootfs = $ROOT_DEV ($ROOT_SIZE bytes), linux_data = $HOME_DEV ($HOME_SIZE bytes)"
echo "restore-partitions: / gets UUID=$ROOT_FS_UUID LABEL=${ROOT_FS_LABEL:-<none>}; /home gets UUID=$HOME_FS_UUID"
if [ "$MODE" != --format ]; then
	echo "restore-partitions: all checks passed; nothing written (re-run with --format to write both partitions)"
	exit 0
fi

[ "$(id -u)" = 0 ] || [ -n "${ERHAI_RESTORE_DEVDIR:-}" ] || die "--format must run as root"
MNT=$(mktemp -d) || die "mktemp failed"
trap 'umount "$MNT" 2>/dev/null || :; rm -rf "$TMPD"; rmdir "$MNT" 2>/dev/null || :' EXIT

# 3. root filesystem: only INCOMPAT features Ext4Dxe reads (RESTORE.md section 1)
mkfs.ext4 -F -b 4096 -U "$ROOT_FS_UUID" ${ROOT_FS_LABEL:+-L "$ROOT_FS_LABEL"} \
  -O ^inline_data,^encrypt,^casefold,^ea_inode,^meta_bg "$ROOT_DEV" || die "mkfs.ext4 $ROOT_DEV failed"
mount "$ROOT_DEV" "$MNT" || die "mount $ROOT_DEV failed"
zstd -dcq "$B/rootfs.tar.zst" | tar --xattrs --xattrs-include='*' --acls --numeric-owner -xpf - -C "$MNT" \
	|| die "extracting rootfs.tar.zst failed"
for d in proc sys dev run home tmp; do mkdir -p "$MNT/$d" || die "mkdir $MNT/$d failed"; done
chmod 1777 "$MNT/tmp" || die "chmod $MNT/tmp failed"
slot=$(readlink "$MNT/boot/erhai") || die "/boot/erhai is not a symlink in the restored tree"
for f in vmlinuz initrd.img dtb cmdline; do
	[ -s "$MNT/boot/$slot/$f" ] || die "/boot/$slot/$f missing or empty in the restored tree"
done
grep -q '^root=PARTLABEL=linux_rootfs ' "$MNT/boot/$slot/cmdline" || die "/boot/$slot/cmdline is not root=PARTLABEL=linux_rootfs"
grep -Eq "^UUID=$ROOT_FS_UUID[[:space:]]+/[[:space:]]" "$MNT/etc/fstab" || die "restored /etc/fstab does not mount / by UUID=$ROOT_FS_UUID"
grep -Eq "^UUID=$HOME_FS_UUID[[:space:]]+/home[[:space:]]" "$MNT/etc/fstab" || die "restored /etc/fstab does not mount /home by UUID=$HOME_FS_UUID"
sync
umount "$MNT" || die "umount $MNT failed"
e2fsck -fn "$ROOT_DEV" || die "e2fsck -fn $ROOT_DEV reports problems"

# 4. /home
mkfs.ext4 -F -b 4096 -U "$HOME_FS_UUID" ${HOME_FS_LABEL:+-L "$HOME_FS_LABEL"} "$HOME_DEV" || die "mkfs.ext4 $HOME_DEV failed"
mount "$HOME_DEV" "$MNT" || die "mount $HOME_DEV failed"
zstd -dcq "$B/home.tar.zst" | tar --xattrs --xattrs-include='*' --acls --numeric-owner -xpf - -C "$MNT" \
	|| die "extracting home.tar.zst failed"
sync
umount "$MNT" || die "umount $MNT failed"
e2fsck -fn "$HOME_DEV" || die "e2fsck -fn $HOME_DEV reports problems"
echo "restore-partitions: done. Next: RESTORE.md section 6 (first boot from the UniXNU menu)"
