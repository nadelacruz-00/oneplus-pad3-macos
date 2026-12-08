<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
# Slot-B re-mark (OPD2415 lab runbook)

OPD2415 lab tooling, not part of the install path; see [OPD2415-PORT.en.md](../../docs/OPD2415-PORT.en.md). This is the fallback that was prepared before the first `fastboot --set-active=a`. It was **never needed**: on the lab tablet `--set-active=a` left `slot-successful:b` at `yes`. Keep it ready in case a rollback to slot B clears that bit.

Use it only after a rollback `fastboot --set-active=b`, and only if `fastboot getvar slot-successful:b` reads `no`. Until then, do at most 2 normal boots of B. Read `slot-retry-count:b` before each one, and stop at 3 or less.

Lab state before the switch (read from the RAM installer): `boot_b` was `/dev/sde` entry 48 with attribute bits 48-54 all set (`0x7f`: priority 3, active, retry 7, successful); `boot_a` was entry 12 with `0x3b` (not successful); `sgdisk -v /dev/sde` reported no problems; the RAM installer has `/bin/sgdisk` and no `qbootctl`. Read your own values; do not reuse these numbers.

Method: boot the RAM installer with `fastboot boot installer.img`. No Ubuntu boot is needed. Send the commands over its serial session.

1. Read-only checks:
   - `readlink -f /dev/disk/by-partlabel/boot_b` gives the node, for example `/dev/sde48`;
   - `sgdisk -i 48 /dev/sde` shows the name `boot_b`;
   - `sgdisk -v /dev/sde` is clean.
2. **[writes to tablet]** `sgdisk -A 48:set:54 /dev/sde` sets the successful bit (bit 54), and rewrites the primary and backup GPT of that LUN. Then `sgdisk -A 48:show /dev/sde` must list bit 54.
3. Return to fastboot (`reboot-bootloader`). `fastboot getvar slot-successful:b` must read `yes`.

The same bit layout covers slot A: bits 48-49 priority, 50 active, 51-53 retry count, 54 successful.
