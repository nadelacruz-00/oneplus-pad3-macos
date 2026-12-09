<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
# AI agent guide: build, install, update and recover (OnePlus Pad 3, OPD2415)

This guide is for an AI coding agent that helps a user with this port on a **OnePlus Pad 3 (OPD2415)**. It is the OPD2415 version of the upstream contract [AGENT-INSTALL.md](AGENT-INSTALL.md), which is for the Pad 2 Pro (OPD2413). Upstream rules stay in force. This guide adds the OPD2415 steps and the lessons from the lab tablet.

Do the states in sequence. Each state has conditions to start and conditions to stop. Do not skip a preview. Do not make up commands. Do not overwrite a backup.

Related documents: [README.md](../README.md) (step by step) · [OPD2415-PORT.en.md](OPD2415-PORT.en.md) (full lab procedure) · [OPD2415-DIAGNOSTICS.md](OPD2415-DIAGNOSTICS.md) · [INSTALL.en.md](INSTALL.en.md) (upstream install and update)

---

## Rules for the agent

1. **Get the user's OK before each command that talks to the tablet.** This includes read-only `fastboot getvar`, `fastboot boot`, each reboot, and each command on the tablet itself.
2. Before `--execute`, `--erase-android`, or a write with `sgdisk` or `dd`, show the plan or the exact commands. Then wait for a clear "yes".
3. Do not publish the bundle, the build output, the Apple inputs, OPD2415 firmware blobs, the tablet serial number or the backups. Do not put the serial number in a commit, a document or an issue.
4. Do not install OxygenOS 16.0.3.500 or later (anti-rollback level 1).
5. Do not use `--slot all`. Do not use `fastboot --set-active=b`. Do not flash critical partitions with fastboot (the ABL refuses them).
6. Do not erase `boot_a`. Do not use `fastbootd`. Use bootloader fastboot only.
7. Change partitions only with `tools/install`. Change the slot attribute bits only with the procedure in [State 5](#state-5-slot-health-after-each-install-or-update).
8. Record each result (log file, hash, getvar output) before the next step. Use evidence, not assumptions.

---

## State 0: Questions (no tablet commands before all answers)

Ask the user each item. Get a clear answer.

1. **Task**: `fresh` (first install; **erases all user data**), `update` (keeps all data), `recover`, or `merge` (merge a new upstream release into the lab branch first).
2. **Tablet**: model OPD2415, 512 GB, 12 GB or 16 GB RAM, bootloader unlocked, `critical unlocked: true`. The lab tablet is 512 GB / 16 GB. Other sizes are not tested on OPD2415.
3. **Layout**: the lab tablet uses `linux-macos`. An `update` must use the installed layout.
4. **Host**: x86_64 Linux or WSL2 with Docker, `/dev/kvm`, about 70 GiB free, Python 3.11 or later, `fastboot`. On WSL2, the tablet uses `usbipd`. After each replug or reset, the user may have to run `usbipd attach` again.
5. **Paths**: Apple inputs (`--inputs`, with `erhai-memory.json` of this tablet), build output (`--output`), and a **new** work directory (`--work`) for each install or update. Keep all of them outside the repository.
6. **Backups**: the location of the full partition backup and the Ubuntu backup. Do not start a `fresh` install without them.

---

## State 1: Check the tablet

Run each command only with the user's OK.

```sh
fastboot devices
export DEVICE_SERIAL=<serial>
fastboot -s "$DEVICE_SERIAL" getvar current-slot
fastboot -s "$DEVICE_SERIAL" getvar slot-successful:a
fastboot -s "$DEVICE_SERIAL" getvar slot-retry-count:a
fastboot -s "$DEVICE_SERIAL" getvar slot-unbootable:a
fastboot -s "$DEVICE_SERIAL" getvar battery-voltage
```

| Result | Action |
|---|---|
| `current-slot: b` and the tablet boot-loops | Go to [State 6](#state-6-recovery), "Boot loop on slot B" |
| `slot-successful:a: no` after an install | Do [State 5](#state-5-slot-health-after-each-install-or-update) before more normal boots |
| `slot-retry-count:a` is 3 or less | Stop. Do State 5 before any normal boot |
| Battery below about 3.9 V | Charge first |

---

## State 2: Build the bundle

```sh
python3 -u tools/build bundle \
  --inputs /path/to/inputs \
  --output /path/to/build \
  --layout linux-macos
```

- The lab build took about 38 minutes on WSL2 when the products were in the cache. A clean build takes about 130 minutes.
- The log must end with `Bundle: .../bundle-linux-macos`. The bundle is private.
- Before you build, keep a copy of the small files of the old bundle (`BOOT.BIN`, `UniXNU.efi`, `esp.fat`, `install.json`, `installer.img`, `stage0.bin`, `VERSION`). Then you can compare and go back.

---

## State 3A: Fresh install (erases all data)

Follow [README.md](../README.md) steps 2 to 9 in sequence. Do not change the sequence. The steps that are special to OPD2415:

- Make slot A the same as slot B before the switch (README step 4).
- Do gates A, B and C, read-only (README step 6). Gate C must end with `Returned to fastboot without issuing storage write commands`.
- `--lab-replace-foreign-gpt` accepts only the recorded GPT of the lab tablet. On another tablet, stop and read the GPT in read-only mode first.
- After the install, do **[State 5](#state-5-slot-health-after-each-install-or-update) immediately**.

---

## State 3B: Update in place (keeps all data)

### Step 1: Preview (read-only)

```sh
python3 -u tools/install update \
  --serial "$DEVICE_SERIAL" \
  --bundle /path/to/build/bundle-linux-macos \
  --work /path/to/new-update-work
```

Show the user the `PLAN` lines. Check these items:
- The last line is `Returned to fastboot without issuing storage write commands`.
- `Installed VERSION` and `Candidate VERSION` are correct.
- The plan writes only to `macos_esp` and, if the boot chain changed, `boot_a`. It says `Android and macOS Data/Root partitions are untouched`.
- To find out if `boot_a` changes, compare `files.uefi_esp.sha256` and `stage0.bin` of the old and the new bundle. If one of them changed, the update re-hooks `boot_a`.

### Step 2: Execute (after the user's "yes")

```sh
python3 -u tools/install update \
  --serial "$DEVICE_SERIAL" \
  --bundle /path/to/build/bundle-linux-macos \
  --work /path/to/new-update-work \
  --execute
```

Tell the user what to expect when `boot_a` changes:
1. The updater writes the ESP files. It keeps `BOOT.PREV.BIN` and `UniXNU.prev.efi`.
2. It puts the RAM installer in `boot_a` for a short time.
3. It does a trial boot of the new `boot_a` from RAM. The tablet can start macOS. **The user must not touch the tablet.** After a maximum of 180 s, the tablet resets into fastboot.
4. It checks the PMIC SDAM2 counters, writes `boot_a`, and reads it back.
5. The log ends with `boot_a (Stage 0/UEFI) and ESP updated. Root and Data were not written.` and the exit status is 0.

If the log stops after a reset, ask the user to run `usbipd attach` again (WSL2).

### Step 3: Check, then do State 5

- The new UniXNU menu appears and the default system starts.
- macOS shows the new version.
- Then do [State 5](#state-5-slot-health-after-each-install-or-update). The update rewrote `boot_a`, so `boot_b` must get the new copy.

---

## State 4: Merge a new upstream release (lab branch)

1. Make a new worktree and branch from the lab branch. Merge the upstream tag.
2. Resolve conflicts:
   - Keep the OPD2415 README. Update `UPSTREAM-README.md` from the new upstream README.
   - Take the upstream install guides and add the OPD2415 pointer again.
   - Keep the OPD2415 values: `project_id = "24976"`, the disk geometry, the slot-A-active types of LUN0 entries 6–9, and the OPD2415 `bdwlan.elf` hash.
3. **Look for silent conflicts.** A merge with no conflict can still break the code. Example (v0.7.1): upstream removed the `const Input &in` parameter of `PumpSession::autoIdentifyTick`, but the OPD2415 warm entry gate reads `in.want.warm`. The fix was to restore the parameter and the call.
4. Run the tests: `tests/installer/test_install.py`, `tests/build/test_build_cache.py`, and each entry of `tests/host-tests.toml` that has its inputs. Some entries need `rustc` or OpenSSL headers. Install them, or report the entries as not run. Do not report them as passed.
5. Then build (State 2) and update (State 3B).

---

## State 5: Slot health (after each install or update)

**Why:** No Android boot-control service runs on this tablet. `boot-switch clear-attempts` resets only the UniXNU counter. If nothing sets the "successful" bit of slot A, the ABL takes one retry from slot A at each boot. When no retries remain, the ABL starts slot B. On the lab tablet, slot B held an old boot chain, so the tablet boot-looped.

Run this in Ubuntu on the tablet (with the user's OK). It does all checks first and stops if a check fails. Replace `<sha256 of the new boot_a image>` with the hash of `boot-target.img` from the update work directory.

```bash
set -e
A=$(readlink -f /dev/disk/by-partlabel/boot_a); B=$(readlink -f /dev/disk/by-partlabel/boot_b)
echo "boot_a=$A boot_b=$B"
[ "$A" = /dev/sde12 ] && [ "$B" = /dev/sde48 ] || { echo "STOP: unexpected boot partitions"; exit 1; }
sudo sgdisk -v /dev/sde | tail -2
sudo sgdisk -i 12 /dev/sde | grep -E 'name|Attribute'; sudo sgdisk -i 48 /dev/sde | grep -E 'name|Attribute'
H=$(sudo sha256sum "$A" | cut -c1-64); echo "boot_a sha256 $H"
[ "$H" = "<sha256 of the new boot_a image>" ] || { echo "STOP: boot_a is not the expected image"; exit 1; }
mkdir -p ~/slot-fix-$(date +%Y%m%d)
sudo dd if="$B" of=~/slot-fix-$(date +%Y%m%d)/boot_b-before.img bs=4M status=none
sudo sgdisk -A 12:set:54 /dev/sde
sudo sgdisk -A 12:show /dev/sde
sudo dd if="$A" of="$B" bs=4M conv=fsync status=progress
sudo sha256sum "$A" "$B"
sudo sgdisk -i 12 /dev/sde | grep -E 'name|Attribute'; sudo sgdisk -i 48 /dev/sde | grep -E 'name|Attribute'
```

The partition numbers `sde12` and `sde48` are from the lab tablet. On another tablet, read them first. If they are different, stop and ask the user.

Check the result:
1. `12:show` lists bit 54.
2. The two `sha256sum` values are the same.
3. `sgdisk -v` finds no problems, and the names stay `boot_a` and `boot_b`.
4. Run `sudo reboot bootloader`. Then `getvar slot-successful:a` must be `yes`.
5. Do two normal boots to Ubuntu. After each boot, read `slot-retry-count:a` in fastboot. The value must not decrease.

---

## State 6: Recovery

| Situation | Action |
|---|---|
| Boot loop on slot B | Hold Volume Down at the reset to get bootloader fastboot. Read State 1. With the user's OK, run `fastboot --set-active=a`, then `fastboot reboot bootloader`, then read `current-slot` again. Then do State 5 |
| The update stopped after a reset | Run `usbipd attach` again on WSL2. If the updater exited with an error, read its log. Do not run it again before you know which step failed |
| The new boot chain does not start | The update keeps `BOOT.PREV.BIN` and `UniXNU.prev.efi`, and the updater rolls back by itself if the trial boot fails. Otherwise run `tools/install update ... --execute` with the old bundle |
| The install stopped after the GPT changed | Run `tools/install resume` with the same `--bundle` and `--work`. Do not run `install` again |
| The slot A retry count is 3 or less | Do not do a normal boot. Do State 5 from Ubuntu with `fastboot boot` of a known Ubuntu boot image, or from the RAM installer |
| Nothing else operates | EDL with the stock firmware package for the firmware version on the tablet |
