<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
# OnePlus Pad 3 (OPD2415) port

This repository is an **unofficial, independent port** of
[yzddmr6/onepluspad-2pro-macos](https://github.com/yzddmr6/onepluspad-2pro-macos)
(native macOS on the OnePlus Pad 2 Pro, OPD2413) to the **OnePlus Pad 3 (OPD2415)**.
It is kept separate from upstream: please report problems with this port here, not upstream.

> **Status: experimental, not yet validated on hardware.** The changes below are verified on the
> build host (host tests) only. Nothing in this port has booted macOS on an OPD2415 yet. Installing
> erases the tablet. Do not use it on a device you are not prepared to recover over EDL.

## Why a port is possible

The Pad 3 and the Pad 2 Pro share the same board ("erhai", Snapdragon 8 Elite SM8750), panel (CSOT XN242),
touch controller (NT36536), keyboard (HID 22d9:3869) and 512 GB disk geometry. The OPD2415-specific
differences found so far are:

| Item | OPD2413 (upstream) | OPD2415 (this port) | Source |
|---|---|---|---|
| `oplusboot.prjname` | 24926 | 24976 | OPPO package metadata; confirmed on device at Gate A |
| GPT `super` last LBA | 3617585 | 3228633 | `OPD2415_EDL.zip:IMAGES/rawprogram0.xml` |
| `userdata` first LBA | 3617586 | 3228634 | same |
| Wi-Fi `bdwlan.elf` | OPD2413 C.34 | OPD2415 16.0.1.302(EX01) `odm.img` | OTA comparison |

The other pinned stock firmware is identical or build drift. `gen80000_zap.mbn` differs only in its OEM signature.

## Bring-up gates

1. **Gate A:** read-only `tools/install inspect` (RAM boot only) confirms the model, `prjname=24976` and the memory map.
   The `lab:` commit adds `--lab-inspect-slot-b` / `--lab-inspect-current-gpt` for a tablet that still runs
   from slot B with its stock GPT. Both flags are refused for every action except `inspect`.
2. **Gate B:** `fastboot boot` of the diagnostic `boot.img`: XNU must start on the OPD2415 bootloader. Nothing is written.
3. **Gate C:** a dry-run install prints only `PLAN` lines.

Upstream's installer requires active **slot A**. Make sure slot A carries the same OPD2415 firmware as slot B
before installing. Never flash an OxygenOS build at or above 16.0.3.500 (anti-rollback).

## Credits

All of the macOS port itself is the work of **[yzddmr6](https://github.com/yzddmr6)** and the upstream contributors,
whose full commit history is preserved in this repository:
[bigshezhang](https://github.com/bigshezhang), [EnglandLobster](https://github.com/EnglandLobster),
leozhang, [xtyxtyx](https://github.com/xtyxtyx), [Jack4A](https://github.com/Jack4A),
[linux0922](https://github.com/linux0922) and [wuyi-levard](https://github.com/wuyi-levard).
Please consider [sponsoring upstream](SPONSORS.md). The third-party projects it builds on are listed in
[NOTICE](NOTICE) and in each file's SPDX header.

The OPD2415 changes are by [nadelacruz-00](https://github.com/nadelacruz-00), with help from Claude (Anthropic).
The Ubuntu side of the planned dual boot uses TheMojoMan's erhai kernel.

## License

Unchanged from upstream: see [NOTICE](NOTICE) and [LICENSES/](LICENSES/). The bundled stock firmware,
including the OPD2415 `bdwlan.elf`, carries a provenance label only (`LicenseRef-OnePlus-C34-Stock`),
which grants no rights. This project is not affiliated with Apple, Qualcomm, OnePlus or the upstream project.
