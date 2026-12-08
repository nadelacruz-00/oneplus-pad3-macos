#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
# RESTORE.md method A, built without root: mkfs.ext4 -d <tarball> (e2fsprogs 1.47.2 + libarchive).
# Host-only. Writes nothing to the tablet.
#
# OPD2415 LAB TOOLING (OnePlus Pad 3), not part of the install path. See docs/OPD2415-PORT.en.md.
# Builds linux_rootfs.img and linux_data.img for the linux-macos layout from the final Ubuntu backup
# (tools/opd2415/ubuntu-migrate/RESTORE.md method A) without root. mkfs.ext4 -d <tar.zst> needs
# e2fsprogs >= 1.47.1 with libarchive (Ubuntu: libarchive13t64). Flashing the images is a separate step,
# and that step writes to the tablet.
#
#   build-ubuntu-images.sh BACKUP_DIR OUTPUT_DIR
#
# BACKUP_DIR holds rootfs.tar.zst, home.tar.zst, identity.env and SHA256SUMS (the verified final backup).
# OUTPUT_DIR (must exist) gets identity.env, linux_rootfs.img (60 GiB) and linux_data.img (about 163 GiB), sparse.
# mkfs.ext4 -d does not carry POSIX ACLs: run systemd-tmpfiles --create on the tablet after the first boot.
set -euo pipefail
B=${1:?usage: build-ubuntu-images.sh BACKUP_DIR OUTPUT_DIR}
W=${2:?usage: build-ubuntu-images.sh BACKUP_DIR OUTPUT_DIR}
B=$(cd -- "$B" && pwd); W=$(cd -- "$W" && pwd)
ROOT_SIZE=64424509440
HOME_SIZE=174726316032
cd "$W"

echo "== $(date +%T) backup + identity checks"
(cd "$B" && sha256sum -c --quiet SHA256SUMS)
zstd -dcq "$B/rootfs.tar.zst" | tar -xOf - ./etc/erhai-migrate/identity.env > "$W/identity.env"
cmp "$W/identity.env" "$B/identity.env"
ROOT_FS_UUID='' ROOT_FS_LABEL='' HOME_FS_UUID='' HOME_FS_LABEL=''
. "$W/identity.env"
echo "ROOT_FS_UUID=$ROOT_FS_UUID LABEL=$ROOT_FS_LABEL HOME_FS_UUID=$HOME_FS_UUID LABEL=$HOME_FS_LABEL"

echo "== $(date +%T) linux_rootfs.img"
rm -f linux_rootfs.img; truncate -s $ROOT_SIZE linux_rootfs.img
mkfs.ext4 -q -F -b 4096 -U "$ROOT_FS_UUID" ${ROOT_FS_LABEL:+-L "$ROOT_FS_LABEL"} \
  -O ^inline_data,^encrypt,^casefold,^ea_inode,^meta_bg -d "$B/rootfs.tar.zst" linux_rootfs.img
echo "== $(date +%T) rootfs built"

echo "== $(date +%T) linux_data.img"
rm -f linux_data.img; truncate -s $HOME_SIZE linux_data.img
mkfs.ext4 -q -F -b 4096 -U "$HOME_FS_UUID" ${HOME_FS_LABEL:+-L "$HOME_FS_LABEL"} -d "$B/home.tar.zst" linux_data.img
echo "== $(date +%T) data built"
echo BUILD-OK
