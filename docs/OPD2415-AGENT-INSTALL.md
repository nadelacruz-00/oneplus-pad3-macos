<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
# AI agent guide: OnePlus Pad 3 (OPD2415)

This guide is for an AI coding agent that helps a user with macOS on a **OnePlus Pad 3 (OPD2415)**. It adds the OPD2415 rules to the upstream guides. The upstream guides stay in force:

- [INSTALL.en.md](INSTALL.en.md): install and update on the tablet. **Use this procedure as the default.**
- [AGENT-INSTALL.en.md](AGENT-INSTALL.en.md): build and install from a computer. Use it only if the user must have a special build.

Related documents: [README.md](../README.md) · [OPD2415-DIAGNOSTICS.md](OPD2415-DIAGNOSTICS.md) · [OPD2415-PORT.en.md](OPD2415-PORT.en.md) (record of the first bring-up)

## Rules for the agent

1. **Get the user's OK before each command that talks to the tablet with fastboot, or that restarts it.** This includes read-only `fastboot getvar` and `fastboot boot`.
2. Before a command that writes to the tablet, show the exact command or the plan. Then wait for a clear "yes".
3. Do not publish Apple files, a bundle, build output, backups or the tablet serial number. Do not put the serial number in a commit, a document or an issue.
4. Do not install OxygenOS 16.0.3.500 or later (anti-rollback level 1).
5. Do not use `--slot all`. Do not use `fastboot --set-active=b`. Do not flash critical partitions with fastboot.
6. Do not erase `boot_a`. Do not use `fastbootd`.
7. Record each result before the next step. Use evidence, not assumptions.

## Find where you operate

The agent can operate **on the tablet itself**, in macOS. Check this first:

```sh
uname -v      # contains onepluspad-2pro-macos-<version> on the tablet
cat "/Library/Application Support/onepluspad-2pro-macos/VERSION"
```

If the kernel version contains `onepluspad-2pro-macos`, this computer is the tablet. Then:

- Read-only commands (`sysctl`, `ioreg`, `sw_vers`) are sufficient for the status. [The diagnostics page](OPD2415-DIAGNOSTICS.md#0170-2026-12-27) gives them.
- A restart stops the agent. The user must do the steps in the boot menu.
- `sudo boot-switch next menu` restarts the tablet immediately. Ask first.

macOS cannot read the slot attributes or the `macos_esp` partition. Use fastboot or Ubuntu for these.

## Install

Follow [Install](../README.md#install) in the README. These items are special to the OPD2415:

- The first screen of the installer must show **OnePlus Pad 3**. If it shows a different model, stop.
- Slot A must be active, with the same firmware version as slot B.
- On a computer build, use `--model opd2415`.

## Update

Follow [Update macOS](../README.md#update-macos) in the README. After the update, check these items:

1. `VERSION` and `sw_vers` show the new versions.
2. The SHA-256 of `/Library/Firmware/WCN7860/bdwlan.elf` is the OPD2415 value in `boards/erhai/board.toml`.
3. `sysctl machdep.erhai_boot_guard machdep.sm8750_last_reset machdep.sm8750_last_panic` shows a healthy start.
4. Wi‑Fi, Bluetooth, the keyboard cover, the stylus and charging operate.

## Merge a new upstream release into this repository

Except for the AirPods HD Mic, the code in this repository must stay the same as the upstream release that the tablet runs. Only these paths are different:

| Path | Rule |
|---|---|
| `README.md`, `PORT-OPD2415.md`, `docs/OPD2415-*.md`, `tools/opd2415/` | Files of this repository. Keep them |
| `UPSTREAM-README.md` | The upstream `README.en.md`, with a note at the top. Make it again for each release |
| `README.en.md` | Not in this repository, because `UPSTREAM-README.md` replaces it |
| `CHANGELOG.md`, `CHANGELOG.en.md` | Two links each go to `UPSTREAM-README.md` |
| `NOTICE` | Two lines about the OPD2415 port |
| `docs/CAPABILITIES.md`, `docs/CAPABILITIES.en.md` | One link each goes to `UPSTREAM-README.md` |
| `drivers/soc/bluetooth/`, `userland/airpods-mic/`, `tests/host-tests.toml`, `tools/build-support/drivers.py` | The [AirPods HD Mic](OPD2415-AIRPODS-MIC.md). Keep its changes and move them to the new driver code |

1. Read the installed version on the tablet. Use the tag of that version.
2. Get only that tag. A fetch of all branches is slow:
   ```sh
   git fetch --no-tags https://github.com/yzddmr6/onepluspad-2pro-macos.git refs/tags/vX.Y.Z:refs/tags/vX.Y.Z
   ```
3. Make sure that the tag commit is the same as the `commit=` line in the installed `VERSION` file. For 1.2.0 it was not: the tag is `f54fbf6c57a8`, and the installed file gives `e48e9c89b93e`, a commit that is not in the public repository.
4. Make a branch and merge the tag. If a code file that is not in the table has a conflict, use the upstream file.
5. Make sure that no code is different. The output must show only the paths in the table:
   ```sh
   git diff --stat vX.Y.Z
   ```
6. Run the host tests on a Linux computer. `tools/pr-check` starts them. On macOS, some tests stop because they need Linux tools.
7. Measure the status again on the tablet, and update the README and the diagnostics page. Do not copy an old result as a new measurement.

`tools/opd2415/ram-copy-a.py` uses `tools/installer/transport.py` and the USB serial shell of the RAM installer from 0.6.x. Nobody tested it with the installer of 0.14.0 or later. To use it, check out commit `5195431`.

## Recovery

| Situation | Action |
|---|---|
| The tablet starts slot B, or stops in fastboot | Refer to [the upstream FAQ](FAQ.en.md#the-tablet-stops-in-fastboot-or-starts-android-without-the-boot-menu). Get the user's OK before `--set-active=a` |
| An install or update stopped | Refer to [the upstream guide](INSTALL.en.md#power-loss-or-reset-midway) |
| macOS does not start | The boot menu uses `BOOT.PREV.BIN`, then selects "Install and update". Refer to [the upstream guide](INSTALL.en.md#the-tablet-does-not-boot) |
| Nothing else operates | EDL with the stock firmware package for the firmware version on the tablet |
