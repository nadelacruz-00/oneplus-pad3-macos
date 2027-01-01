<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
# OnePlus Pad 3 (OPD2415) port

This repository started as an independent port of [yzddmr6/onepluspad-2pro-macos](https://github.com/yzddmr6/onepluspad-2pro-macos) (native macOS on the OnePlus Pad 2 Pro, OPD2413) to the **OnePlus Pad 3 (OPD2415)**.

> **Status (2027-01-02): the port is part of upstream.** Upstream includes the OPD2415 as a community port since 0.14.0. The lab tablet runs the upstream release 1.3.0 with one local Bluetooth addition, which is not in this branch. The code in this branch is the upstream 1.3.0 code. Only the OPD2415 documents and [tools/opd2415/](tools/opd2415/) are different.

## Board differences

The Pad 3 and the Pad 2 Pro have the same board ("erhai", Snapdragon 8 Elite SM8750) and the same panel (CSOT XN242). They also have the same touch controller (NT36536) and keyboard cover (HID 22d9:3869).

| Item | OPD2413 | OPD2415 | Source |
|---|---|---|---|
| `oplusboot.prjname` | 24926 | 24976 | Read on the tablet (2026-12-08) |
| GPT `super` last LBA | 3617585 | 3228633 | `OPD2415_EDL.zip:IMAGES/rawprogram0.xml` |
| `userdata` first LBA | 3617586 | 3228634 | Same file |
| Wi‑Fi `bdwlan.elf` | OPD2413 C.34 | OPD2415 16.0.1.302 (EX01), `odm.img` | OTA comparison |

The other stock firmware files are the same, or they have only small build differences. `gen80000_zap.mbn` has a different OEM signature only.

## What happened to each change of this fork

The last commit with the code of this fork is `5195431` (0.12.3).

| Change in this fork | In upstream 0.17.0 | Result |
|---|---|---|
| Disk geometry and project ID | `[[variants]]` `opd2415` in `boards/erhai/board.toml`. The installer finds the model from the GPT | Replaced |
| `vbmeta` GPT types for active slot A | The installer accepts the two sequences | Replaced |
| `bdwlan.elf` | `firmware/vendor/erhai/WCN7860/opd2415/bdwlan.elf`, the same file (SHA-256 `8d7fd146…`). It is also the file on the lab tablet | Replaced |
| Mac key layout for the detached keyboard cover (upstream PR #390) | `drivers/board/erhai/keyboard/` | Replaced |
| Slot A "successful" mark by hand | The installer sets the mark since 0.15.0 | Replaced |
| Installer options `--lab-*` for the GPT of the lab tablet | Not in upstream | Removed. The tablet has the upstream layout, so they are not necessary |
| `--keep-android-linux` over the 0.7.x layout | Not in upstream | Removed. The tablet does not have the 0.7.x layout |
| RAM installer: open the USB serial port again, and wait for the shell | Upstream changed these files. The install operates on the tablet, without the USB serial port | Removed |
| ADSP firmware from the active slot first | Upstream reads `modem_a`, then `modem_b` | Removed. The result is the same when slot A is active |
| OPD2415 charge limits | Refer to [Charging limits](#charging-limits) | **Removed. Upstream limits apply** |

## Charging limits

This is the one change that makes the tablet operate differently.

Up to 0.12.3, this fork set `[power] stock_variant = "unknown"`. This setting kept the two charge pumps off, because the battery gauge type and its qualification were not confirmed on the tablet. The fork also had these stricter limits for a declared variant:

- No fast charging above 90 % SOC, or with a battery voltage below 3600 mV.
- No fast charging below 0 °C or above 49.0 °C, and none above 43.0 °C at 55 % SOC or more.
- Lower current steps when the tablet is warm.
- A maximum of 45 minutes of pump time for each connection.
- PPS off, because the PPS power class (33 W or 55 W) was not known.

Upstream 0.17.0 does not have these limits or that setting. It uses the stock 80 W tables of project 24976 for all models, with the cell temperature and the state of the cell (`drivers/board/erhai/charge/ChargeEnvelope.h`, `drivers/board/erhai/pump/PumpSession.h`). The upstream source gives the stock dtbo of the OPD2413 C.34 and the OPD2415 16.0.1.302 as the origin of these tables.

The lab tablet operates with the upstream code. On 2026-12-27, PPS charging started, and the battery gauge gave correct data. Refer to [the diagnostics page](docs/OPD2415-DIAGNOSTICS.md#battery-and-charging). Nobody measured a full charge or a SUPERVOOC session on the Pad 3.

## History

| Date | Version | Event |
|---|---|---|
| 2026-12-08 | 0.6.1, 0.6.3 | First install on the lab tablet, then the first update. Refer to [the bring-up record](docs/OPD2415-PORT.en.md) |
| 2026-12-14 | 0.10.1 | macOS installed again for the new partition layout |
| 2026-12-18 | 0.12.3 | Last version with code of this fork |
| 2026-12-27 | 0.17.0 | Unmodified upstream release |
| 2026-12-31 | 1.2.0 | Upstream release, with a local Bluetooth addition on the tablet |
| 2027-01-02 | 1.3.0 | Upstream release, with the same local addition |

## Credits

All of the macOS port itself is the work of **[yzddmr6](https://github.com/yzddmr6)** and the upstream contributors, whose full commit history is preserved in this repository. Please consider [sponsoring upstream](SPONSORS.md). The third-party projects it builds on are listed in [NOTICE](NOTICE) and in each file's SPDX header.

The OPD2415 changes are by [nadelacruz-00](https://github.com/nadelacruz-00), with help from Claude (Anthropic). The Ubuntu side of the dual boot uses TheMojoMan's erhai kernel.

## License

Unchanged from upstream: see [NOTICE](NOTICE) and [LICENSES/](LICENSES/). The bundled stock firmware, including the OPD2415 `bdwlan.elf`, carries a provenance label only (`LicenseRef-OnePlus-C34-Stock`), which grants no rights. This project is not affiliated with Apple, Qualcomm, OnePlus or the upstream project.
