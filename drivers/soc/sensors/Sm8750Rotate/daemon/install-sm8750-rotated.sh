#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Copyright (c) 2026, Leo Zhang. All rights reserved.
# install-sm8750-rotated.sh [DIR]: on the tablet, as root (the USB root shell, or the Data seed's boot job through
# tooling/k27/stage-soft-metal.py --boot-run). Puts the agent from DIR (default /private/var/piano/rotated, where stage-soft-metal.py
# --file stages it) at /usr/local/libexec/sm8750-rotated and its launchd job in /Library/LaunchAgents, both owned by root (launchd
# refuses a job file that is not), then loads it into the console user's session if someone is logged in; otherwise the next login
# window or login takes it. The agent still does nothing without the kernel boot argument sm8750-rotate (docs/drivers/sensors.md 5a).
# Undo: launchctl bootout gui/<uid>/org.erhai.sm8750-rotated; rm /Library/LaunchAgents/org.erhai.sm8750-rotated.plist
#       /usr/local/libexec/sm8750-rotated
set -eu
S=${1:-/private/var/piano/rotated}
JOB=/Library/LaunchAgents/org.erhai.sm8750-rotated.plist
[ "$(id -u)" = 0 ] || { echo "install-sm8750-rotated.sh: run as root" >&2; exit 1; }
install -d -o root -g wheel -m 755 /usr/local/libexec
install -o root -g wheel -m 755 "$S/sm8750-rotated" /usr/local/libexec/sm8750-rotated
install -o root -g wheel -m 644 "$S/org.erhai.sm8750-rotated.plist" "$JOB"
U=$(stat -f %u /dev/console 2>/dev/null || echo 0)
if [ "$U" != 0 ]; then
  launchctl bootout "gui/$U/org.erhai.sm8750-rotated" 2>/dev/null || true
  launchctl bootstrap "gui/$U" "$JOB" 2>/dev/null || echo "install-sm8750-rotated.sh: launchctl bootstrap gui/$U failed (it loads at the next login)" >&2
fi
echo "install-sm8750-rotated.sh: installed; $(/usr/local/libexec/sm8750-rotated --probe | head -1)"
