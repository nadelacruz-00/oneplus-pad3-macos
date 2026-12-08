#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Refresh ubuntu-migrate/port/ from the lab port checkout, read-only (git archive; no commit, no checkout).
# Only source files are taken: the boot-switch tool and its build closure. No firmware blobs.
# port/ is generated, not committed (.gitignore); run this before copying the kit to the tablet.
#   usage: tools/snapshot-port.sh [PORT_REPO] [REV]   (default: the checkout that holds this kit, HEAD)
set -eu
kit=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
repo=${1:-$(CDPATH='' cd -- "$kit/../../.." && pwd)}
rev=${2:-HEAD}
paths="tools/boot-switch/boot-switch.c tools/boot-switch/build.py tools/boot-switch/linux
boot/menu/config.py boot/stage0/handoff.h tools/boot-hook.py tools/installer/layout.py
boards/erhai/board.toml boards/erhai/gop.toml VERSION LICENSE"
commit=$(git -C "$repo" rev-parse "$rev")
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
# shellcheck disable=SC2086
git -C "$repo" archive "$commit" $paths | tar -x -C "$tmp"
{
	echo "repo=$repo"
	echo "branch=$(git -C "$repo" rev-parse --abbrev-ref HEAD)"
	echo "commit=$commit"
	echo "paths=$(echo $paths)"
} > "$tmp/SNAPSHOT"
rm -rf "$kit/port"
mv "$tmp" "$kit/port"
trap - EXIT
chmod 0755 "$kit/port"
(cd "$kit/port" && find . -type f ! -name SHA256SUMS -print0 | sort -z | xargs -0 sha256sum > SHA256SUMS)
echo "port snapshot: $commit -> $kit/port"
