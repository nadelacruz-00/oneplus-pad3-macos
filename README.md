<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
<div align="center">

# Native macOS on the OnePlus Pad 3 (OPD2415)

**The OnePlus Pad 3 community port of [yzddmr6/onepluspad-2pro-macos](https://github.com/yzddmr6/onepluspad-2pro-macos), upstream since 0.14.0**

Original port by [@nadelacruz-00](https://github.com/nadelacruz-00). This repository holds the Pad 3 notes, test results and tools.

[Status](#status) · [Findings](#findings) · [Install](#install) · [Updating](#update-macos) · [Recovery](#if-a-problem-occurs) · [Files](#files-for-the-opd2415) · [Agent guide](docs/OPD2415-AGENT-INSTALL.md) · [Credits](#credits)

</div>

> [!CAUTION]
> **The install erases the tablet and writes the slot A boot chain.** An error can make the tablet unbootable. The OPD2415 is a community port in upstream. The upstream maintainer did not verify it on a device. Do not start if you cannot recover the tablet with EDL (Qualcomm emergency download).

macOS 27.3.1 runs natively on a OnePlus Pad 3. The lab tablet runs the **upstream release 1.3.0** with one addition, the [AirPods HD Mic](docs/OPD2415-AIRPODS-MIC.md). Ubuntu is on the same tablet.

**A special build for the Pad 3 is not necessary now.** Upstream includes the OPD2415 since 0.14.0, and its installer finds the model automatically. The source code in this repository is the upstream 1.3.0 code and the AirPods HD Mic. This repository also adds the OPD2415 documents, the lab results and the tools in [tools/opd2415/](tools/opd2415/).

The [upstream README](UPSTREAM-README.md) has the feature list, the FAQ and the design description.

## Status

These results are from the lab tablet: OPD2415, 512 GB, 16 GB RAM, upstream 0.17.0, macOS 27.3.1 (26C91), 2026-12-27. Only the AirPods line is from 1.2.0. Nobody measured the other lines again on 1.2.0 or 1.3.0.

The "Evidence" column tells how each result was found:

- **Measured**: read from the drivers on the tablet on 2026-12-27. [The diagnostics page](docs/OPD2415-DIAGNOSTICS.md#0170-2026-12-27) gives the commands and values.
- **Earlier test**: tested on the tablet with an earlier version. Nobody repeated the test on 0.17.0.
- **Upstream**: the upstream release notes give this. Nobody tested it on the Pad 3.

| | Feature | Result on the OnePlus Pad 3 | Evidence |
| :---: | --- | --- | --- |
| ✅ | Model | The installed Wi‑Fi board file is the OPD2415 file. Thus the installer found the correct model. macOS shows the name "OnePlus Pad 2 Pro", because `boards/erhai/board.toml` has one `product-name` for all models | Measured |
| 🟡 | Boot | macOS starts. One start stopped, and the boot guard restarted the tablet. Refer to [A start that stopped](#a-start-that-stopped) | Measured |
| ✅ | Screen | 3392×2400 at 120 Hz, with 90 Hz and 144 Hz modes. 0 underruns and 0 late frames in 71 minutes | Measured |
| ✅ | GPU | The upstream Metal driver (TurnipMetal) operates, with no GPU recovery | Measured |
| ✅ | Touchscreen | Operates, with 0 errors | Measured |
| ✅ | Keyboard cover and trackpad, attached | Operate, with 0 CRC errors | Measured |
| ✅ | Keyboard cover, detached | Connected over Bluetooth LE. Typing and the trackpad operated on 0.12.3. Since 0.17.0, macOS shows a connection request when you attach the cover | Connection measured, typing from an earlier test |
| ✅ | Stylus (OnePlus Stylo 2) | Connects automatically and gives input (pen type 3). Upstream added pressure and tilt for apps in 0.17.0 | Input measured, pressure and tilt from upstream |
| ✅ | Stylus charging | The CPS8601 charger is ready. It charged an attached pen on 0.12.x | Earlier test |
| ✅ | Wi‑Fi | Wi‑Fi 6, 5 GHz, 160 MHz channel, 2402 Mbit/s link rate | Measured |
| ✅ | Bluetooth | Operates (WCN7860, firmware `BTFW.GANGES`) | Measured |
| 🟡 | AirPods microphone | Records with the [AirPods HD Mic](docs/OPD2415-AIRPODS-MIC.md) of this repository. The longer tests are not done. Upstream 1.3.0 supports the usual AirPods input. Nobody recorded a test of it on this tablet with 1.3.0 | User report on 1.2.0 (2026-12-31) |
| ✅ | Fast charging (PPS) | Operates. A 65 W USB PD charger with PPS gave a peak input of 28.6 W through the charge pumps. Refer to [Charging](#charging) | Measured |
| 🟡 | Fast charging (SUPERVOOC) | Upstream permits a maximum of 80 W. Nobody recorded a SUPERVOOC session on the Pad 3 | Upstream |
| ✅ | Cameras | macOS shows the front camera and the rear camera. The front camera operated in Photo Booth on an earlier version | List measured, picture from an earlier test |
| ✅ | Audio | macOS shows the built-in microphones and speakers | List measured |
| ✅ | Memory | Swap is encrypted | Measured |
| ✅ | Ubuntu dual boot | The boot menu finds Ubuntu on the tablet (`have-linux = Yes`) | Measured |
| 🟡 | AirDrop | Upstream says that it operates with an Apple Account signed in, since 0.16.0. Before that, it operated on the Pad 3 only without one | Upstream |
| 🟡 | External displays, docks, sleep | Refer to the [upstream status tables](UPSTREAM-README.md#status) | Upstream |

## Findings

### Differences from the Pad 2 Pro

| Item | OPD2413 (Pad 2 Pro) | OPD2415 (Pad 3) | Where upstream has it |
|---|---|---|---|
| GPT `super` last LBA | 3617585 | **3228633** | `boards/erhai/board.toml`, `[[variants]]` |
| `oplusboot.prjname` | 24926 (24976 with the global OxygenOS) | **24976** | Same place. The installer uses the GPT to find the model, not this number |
| Wi‑Fi `bdwlan.elf` | OPD2413 file | **OPD2415 16.0.1.302 (EX01)** | `firmware/vendor/erhai/WCN7860/opd2415/` |
| LUN0 GPT types of `vbmeta_system` and `vbmeta_vendor` | One sequence | **Can be the opposite** after `--set-active` | The installer accepts the two sequences |

[PORT-OPD2415.md](PORT-OPD2415.md) tells what happened to each change that this fork had.

### A start that stopped

On 2026-12-27 at 19:51, macOS started and then stopped. The boot guard restarted the tablet, and the start at 19:52 was good. The driver gives this cause:

```
machdep.sm8750_last_reset: the boot guard's reset: a CPU stopped taking interrupts
```

The upstream notes for 0.16.0 and 0.17.0 describe a similar problem. In approximately 1 of 50 starts, a CPU core goes to sleep and does not wake. The 0.17.0 notes say that the cores now begin to sleep later, to prevent this. This tablet had the reset **on 0.17.0**. Thus the problem is possibly not fully corrected, or this is a different problem. There was no kernel panic record, and no action was necessary.

### Charging

Before 0.17.0, this fork kept fast charging off, because the battery gauge type of the Pad 3 was not known. The lab tablet now runs the upstream charging code, and that code uses fast charging:

- With a 65 W USB PD charger (PPS 3.3 V to 16 V, 3 A), the tablet used PPS through the charge pumps. The peak input was 28.6 W, and the last request was 9.58 V at 2.9 A. This connection continued for 155 s. The battery level at that time is not known, thus this is not the maximum.
- With the battery at 98 %, the tablet used the usual 9 V charging. The driver gave the reason "pump done".
- The battery gauge gives correct data: 6 cycles, 12271 mAh of 12350 mAh, 27.0 °C.
- The stricter OPD2415 limits of this fork (`ChargeLimits.h`) are **not** in 0.17.0 and not in this repository now. Upstream uses the stock 80 W limits of project 24976 for all models. [PORT-OPD2415.md](PORT-OPD2415.md#charging-limits) gives the difference.

Upstream also reads the battery gauge of the European Pad 3 directly since 0.17.0. Before that, the European model showed 50 % and did not charge.

### Window drags

On 0.6.3 and 0.7.1, a window drag gave approximately 40 fps. On 0.12.0, drags were smooth (user report). Upstream changed the graphics driver in 0.15.0 and measured approximately 112 fps on the Pad 2 Pro. Nobody measured a drag on the Pad 3 with 0.17.0. [The diagnostics page](docs/OPD2415-DIAGNOSTICS.md) has the commands and the earlier traces.

## Install

> [!WARNING]
> **Do not install OxygenOS 16.0.3.500 or a later version.** These versions increase the anti-rollback index.
>
> **Do not use `fastboot --slot all`.** Do not erase `boot_a`.

Use the upstream installer. You do not have to build software, and you do not need Linux or WSL2. **The lab tablet did not test this procedure as a new install on stock firmware.**

1. Make a backup of all your files. The install erases Android, Linux and macOS data.
2. Read the [upstream installation guide](docs/INSTALL.en.md#preparation). The tablet must have 512 GB or 256 GB of storage, and 12 GB or 16 GB of RAM. The bootloader must be unlocked, and **slot A must be active**.
3. Download `installer.img` from the [latest upstream release](https://github.com/yzddmr6/onepluspad-2pro-macos/releases/latest).
4. Put the tablet in bootloader fastboot. Then start the installer from RAM. This command does not write to the tablet:
   ```sh
   fastboot -s <SN> boot installer.img
   ```
5. On the first screen, make sure that the model is **OnePlus Pad 3**. If it is not, stop. A tablet that had the full OPD2413 system can have the OPD2413 partition table. Refer to the [upstream FAQ](docs/FAQ.en.md#which-devices-are-supported).
6. Do the steps on the tablet. ⚠️ The tablet writes data only after you hold "Hold 2 s to start".

If slot B is active, do not use only `--set-active=a`. The firmware of slot A can be older than the firmware of slot B. The upstream guide tells how to put the same version on slot A from the stock system. If you do not have the stock system (for example, only Ubuntu), refer to the [slot A alignment](docs/OPD2415-PORT.en.md#slot-a-alignment) of the lab tablet.

To move an existing Ubuntu into the new layout, refer to the [Ubuntu migration kit](tools/opd2415/ubuntu-migrate/README.md) and the [Ubuntu restore](docs/OPD2415-PORT.en.md#ubuntu-restore).

## Update macOS

An update keeps your files, accounts, apps and Ubuntu.

| Installed version | Procedure |
|---|---|
| 1.3.0 or later | Use the macOS status bar, or the procedure for 0.17.0 |
| 0.17.0 to 1.2.0 | In the boot menu, select "Install and update", then "Check for update". Hold to start. Restart, select "Install and update" again, then "Update to N". A computer is not necessary |
| 0.16.0 or earlier | Run `fastboot boot` with the new `installer.img`, then select "Update to N" |

To open the boot menu from macOS, run `sudo boot-switch next menu`.

**Do not select "Clean install" or "Reinstall macOS" for an update.** They erase files.

Refer to the [upstream upgrade guide](docs/INSTALL.en.md#upgrade). An update that also changes the macOS version downloads approximately 13 GiB, and it needs two free areas of 24 GiB.

To check the installed version, run these commands in macOS:

```sh
cat "/Library/Application Support/onepluspad-2pro-macos/VERSION"
sw_vers
```

### Slot health

Since 0.15.0, the upstream installer marks slot A as successful at the end of each install and update. Thus the bootloader does not count the starts. The manual procedure in the earlier versions of this page is not necessary now.

The installer does not write slot B. If you copied `boot_a` to `boot_b` for an earlier version, `boot_b` keeps that earlier version.

## If a problem occurs

| Problem | Action |
|---|---|
| You must get to fastboot | Hold Volume Down and Power for approximately 10 s. Or select `Fastboot` in the boot menu |
| The tablet restarts one time during a start | Let it start again. Then run `sysctl machdep.sm8750_last_reset`. Refer to [A start that stopped](#a-start-that-stopped) |
| The install or update stopped before the end | Start `installer.img` again and select the first option. Refer to [the upstream guide](docs/INSTALL.en.md#power-loss-or-reset-midway) |
| macOS does not start two times | The boot menu selects "Install and update". Refer to [the upstream guide](docs/INSTALL.en.md#the-tablet-does-not-boot) |
| The tablet stops in fastboot, or starts slot B | Refer to [the upstream FAQ](docs/FAQ.en.md#the-tablet-stops-in-fastboot-or-starts-android-without-the-boot-menu) |
| The stylus does not write | Attach the pen one time, then remove it. Run `erhai-pen status`. Refer to [the upstream FAQ](docs/FAQ.en.md#what-if-the-stylus-does-not-write) |
| The keyboard cover does not operate when detached | Attach it, and accept the connection request. Refer to [the upstream FAQ](docs/FAQ.en.md#how-do-i-go-on-using-the-keyboard-cover-off-the-tablet) |
| A new Ubuntu kernel does not boot | In an Ubuntu that starts, run `sudo /usr/lib/erhai-migrate/erhai-uefi rollback` |
| Nothing else operates | Use EDL with the stock firmware package for your firmware version |

Report a problem that is special to the Pad 3 in this repository. Except for the AirPods HD Mic, the code is the upstream code, so upstream must make the correction.

## Files for the OPD2415

| Path | Contents |
|---|---|
| [PORT-OPD2415.md](PORT-OPD2415.md) | Board differences, and what happened to each change of this fork |
| [docs/OPD2415-DIAGNOSTICS.md](docs/OPD2415-DIAGNOSTICS.md) | Diagnostic commands and measured results, 0.17.0 and earlier |
| [docs/OPD2415-AIRPODS-MIC.md](docs/OPD2415-AIRPODS-MIC.md) | The AirPods microphone input: design, checks and test results |
| [docs/OPD2415-AGENT-INSTALL.md](docs/OPD2415-AGENT-INSTALL.md) | Procedure for AI agents: check, install, update, and merge a new upstream release |
| [docs/OPD2415-PORT.en.md](docs/OPD2415-PORT.en.md) | Lab record of the first bring-up (0.6.x), with the slot A alignment and the Ubuntu migration |
| [tools/opd2415/](tools/opd2415/) | Scripts for slot alignment, Ubuntu migration, image build and `/home` restore |
| [UPSTREAM-README.md](UPSTREAM-README.md) | The upstream README |

The earlier OPD2415 code (installer lab options, charge limits) is in the Git history. The last commit with that code is `5195431`.

## Credits

**[yzddmr6](https://github.com/yzddmr6)** and the upstream contributors wrote the macOS port. This repository keeps their full history. Please think about [sponsoring upstream](SPONSORS.md).

[nadelacruz-00](https://github.com/nadelacruz-00) made the OPD2415 port, with help from Claude (Anthropic). The Ubuntu side of the dual boot uses TheMojoMan's erhai kernel.

## License and disclaimer

The license terms are the same as upstream. Refer to [NOTICE](NOTICE) and [LICENSES/](LICENSES/).

This repository does not contain Apple files. The stock firmware in the repository includes the OPD2415 `bdwlan.elf`. Its label records only where it came from. The label gives no rights.

This project has no relation to Apple, Qualcomm, OnePlus or the upstream project. You use it at your own risk. Read the [upstream disclaimer](UPSTREAM-README.md#disclaimer).
