<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
# OnePlus Pad 3 (OPD2415) port

This repository is an **unofficial, independent port** of
[yzddmr6/onepluspad-2pro-macos](https://github.com/yzddmr6/onepluspad-2pro-macos)
(native macOS on the OnePlus Pad 2 Pro, OPD2413) to the **OnePlus Pad 3 (OPD2415)**.
It is kept separate from upstream: please report problems with this port here, not upstream.

> **Status: experimental.** Gate A (read-only RAM installer inspect) passes on an OPD2415: the model
> check passes, `oplusboot.prjname=24976` and the GPT geometry are confirmed on the device. Gate B
> passes: the diagnostic XNU kernel boots from RAM on the OPD2415 bootloader (display, RAM, thermal,
> keyboard and audio drivers start). Gate C passes: the read-only install plan is complete. macOS is
> installed and boots on an OPD2415: 0.6.1 was installed on 2026-12-08 and updated in place to 0.6.3 the
> same day. Ubuntu was restored next to it and boots from the UniXNU menu. Installing erases the tablet. Do not use it on a
> device you are not prepared to recover over EDL.

## Verified on the OPD2415 (macOS 0.6.3)

| | Feature | Result on the lab tablet |
| :---: | --- | --- |
| ✅ | Boot, display, touch, keyboard cover, Wi‑Fi, charging | Work as on the Pad 2 Pro |
| ✅ | Bluetooth | Works (WCN7860 firmware `BTFW.GANGES`) |
| ✅ | Ubuntu dual boot | `linux_rootfs` flashed from a prebuilt image, `/home` restored from an external SSD; boots from the UniXNU menu |
| ✅ | In-place update | `tools/install update` from 0.6.1 to 0.6.3 (only `BOOT.BIN` changed) |
| 🟡 | Window dragging | Panel runs at 120 Hz and the cursor is smooth, but dragging a window runs at about 40 fps: each frame takes about 20 ms of GPU time at the fused 1100 MHz maximum, whatever the scale. Probably the same on the Pad 2 Pro |
| ❌ | Stylus (OnePlus Stylo 2) | Pen scanning turns on without error, but the touch controller sends no pen reports; the same pen works under Ubuntu. Under investigation |
| ❌ | Stylus charging | Not supported under macOS (as upstream) |

## Why a port is possible

The Pad 3 and the Pad 2 Pro share the same board ("erhai", Snapdragon 8 Elite SM8750), panel (CSOT XN242),
touch controller (NT36536), keyboard (HID 22d9:3869) and 512 GB disk geometry. The OPD2415-specific
differences found so far are:

| Item | OPD2413 (upstream) | OPD2415 (this port) | Source |
|---|---|---|---|
| `oplusboot.prjname` | 24926 | 24976 | Confirmed on device (Gate A) |
| GPT `super` last LBA | 3617585 | 3228633 | `OPD2415_EDL.zip:IMAGES/rawprogram0.xml` |
| `userdata` first LBA | 3617586 | 3228634 | same |
| Wi-Fi `bdwlan.elf` | OPD2413 C.34 | OPD2415 16.0.1.302(EX01) `odm.img` | OTA comparison |

The other pinned stock firmware is identical or build drift. `gen80000_zap.mbn` differs only in its OEM signature.

## Bring-up gates

1. **Gate A:** read-only `tools/install inspect` (RAM boot only) confirms the model, `prjname=24976` and the memory map.
   The `lab:` commit adds `--lab-inspect-slot-b` / `--lab-inspect-current-gpt` for a tablet that still runs
   from slot B with its stock GPT. Both flags are refused for every action except `inspect`.
   Driving the installer from Windows through WSL2/usbipd resets the USB link after the RAM installer
   configures its serial gadget; the `lab:` init change reopens the port instead of letting init exit
   (which panicked the kernel).
2. **Gate B:** `fastboot boot` of the diagnostic `boot.img`: XNU must start on the OPD2415 bootloader. Nothing is written.
   Passed: XNU ran the full 300 s and reset itself. The diagnostic image has no `native-ufs-root=1`, so the UFS
   host is never brought up and `ErhaiAdsp` reports `error 6` (ENXIO) for `modem:adsp_dtb`; that is expected
   there. The OPD2415 modem image has the `image/adsp_dtb.*` and `image/adsp.*` files the driver expects.
   With the `lab:` ADSP change below, that boot logs `NativeUfs is not in root mode` and `ENODEV` at once
   instead of retrying for about two minutes.
3. **Gate C:** a dry-run install prints only `PLAN` lines. Passed on 2026-12-08 with `--lab-preview-slot-b` and a
   since-retired preview flag: the lab tablet runs slot B and carries a third-party Ubuntu GPT after partition 14.
   `--lab-replace-foreign-gpt` now covers that GPT: it accepts only the exact recorded table
   (`layout.LAB_FOREIGN_GPT`), prints the read-only plan without `--erase-android`, and still requires active
   slot A to install. `--lab-preview-slot-b` is refused with `--erase-android`.

## ADSP firmware slot

`ErhaiAdsp` reads the ADSP images from the active slot's modem partition first (`drivers/soc/power/PianoPower/PianoAdspFirmware.c`;
before 0.7.2 it was part of `erhai-adsp.patch`). XNU never sees `androidboot.slot_suffix`: stage0 reads only the boot mode from the ABL
command line, and the XNU command line is the build's boot-args plus the boot menu's. The driver therefore reads the
GPT entries of `modem_a` and `modem_b`: Qualcomm's ABL sets attribute bit 50 (active) on every partition of the
active slot. The lab tablet's GPT backup (LUN 4, 2026-12-07, current slot B) holds `modem_a` `0x103b000000000000` and
`modem_b` `0x107f000000000000`. The boot-arg `erhai-adsp-slot=a|b` overrides the choice; the build does not set it.
The slot counts as known when the override is set, when exactly one partition is active, or when one is inactive and
the other was not found. Then a lookup miss (`ENXIO`) or a failed read (`EIO`) on that slot's partition is retried
(about two minutes); the other slot's partition is not mounted in its place. The other slot's partition is used only
when the slot's own partition reads but holds no ADSP images (`EFTYPE`/`ENOENT`), and the log says so. If neither
partition or both are active, the order is `modem_a`, then `modem_b`, with the old fallback. A found partition whose
GPT entry does not read gives `EIO` (retried) instead of a guessed order. A partition is used only when both
`image/adsp_dtb` and `image/adsp` headers are on it. The log gives a result code for each partition (`ok`,
`ENXIO`, `EFTYPE`, `ENOENT`, `EIO`, `not tried`). The driver fails at once with `ENODEV` without `native-ufs-root`,
or when NativeUfs reports a failed bring-up and no modem partition was found. When NativeUfs is up but neither
partition is found, the driver retries with `ENXIO`: `native_ufs_part_find` returns 0 both for a missing name and
for a failed GPT read. Partitions that are present but hold no firmware give `EFTYPE` with no retry. On a device
where only the inactive slot's modem partition exists, the driver retries and then gives up with `ENXIO`.

## Charging limits

`drivers/soc/power/ChargeLimits.h` holds the fast-path (SUPERVOOC and PPS through the pumps) limits for each project.
`[installer] project_id` in `boards/erhai/board.toml` selects them. It is the value the installer checks against
`oplusboot.prjname`. A project without a profile gets no pump session; the buck still charges.

OPD2415 also needs `[power] stock_variant`: `"maxim"` (stock overlays 03/12/15) or `"bq27541"` (07/08/14, EU). It ships
as `"unknown"`, which keeps both pumps off (no SUPERVOOC, no PPS, buck only). Change it only after the variant and
the gauge's `auth == 1 && hmac == 1` have been confirmed on the tablet, and after the level-to-current table
(`vooc_curr_table_type` 3) has been decoded or the reading below accepted.

- OPD2413 (24926) keeps the upstream behaviour.
- OPD2415 (24976) with a declared variant adds the stock entry gates of the OTA dtbo. Stock compares them with the
  shell temperature. The port reads no shell sensor, so it uses the battery temperature plus 1.0 C as a stand-in.
  That offset is an assumption, not a measured bound. The gates are:
  - no fast entry with the battery below 0 C, or above 50.0 C on the stand-in (battery 49.0 C);
  - none above 90 % SOC;
  - none above 44.0 C on the stand-in (battery 43.0 C) at 55 % SOC or more, or at 4000 mV or more;
  - none below 3600 mV.

  The gates apply at every SUPERVOOC handshake, the pump's own re-handshakes included. The pump re-handshakes when
  the stand-in rises above the warm threshold, so a session ends there (pumps off, buck charging) if the warm gate
  applies. As in stock, the warm threshold then drops to 42.0 C for the rest of the plug-in, and after a full at or
  above it no fast entry at or above it at all. Stock's step (`VOOC_TEMP_RANGE_THD`) and the release after a warm
  full (`BATT_TEMP_HYST`) are not in the source examined; 2.0 C is assumed for both.
- OPD2415 also adds the shell-temperature current gears on the same stand-in. Stock gives the gears as current
  levels 22/19/14/10. Read through the source's 7-bit table as battery current and halved by the 2:1 pumps, they
  become bus codes 55/47/35/27 (5.5/4.7/3.5/2.7 A). This is a reading, not a decode of `vooc_curr_table_type` 3.
- PPS is off on OPD2415 until its PPS power class (33 W or 55 W) is known.
- On OPD2415 the buck's stall re-arms are capped at two per attachment, whether or not a variant is declared. Only
  re-arms without a recovery count: 30 minutes of charge current in all since the last re-arm give the count back,
  and a stall that ends with charge current (a load lull) leaves one. Once 7.8 hours (the firmware's charge timeout,
  sleep included) have passed since the last re-arm, one more is allowed. A plugged-in tablet is therefore never
  left stopped for good, and a stop that a re-arm does not end is re-armed twice, then once every 7.8 hours.

Both projects share two limits:
- A pump session needs a qualified cell (gauge auth and hmac both 1), and a session whose cell stops being known or
  qualified is withdrawn.
- One attachment's pump time is bounded at 45 minutes, all sessions together. The budget is kept while the plug is
  still detected, even across a loss of VBUS, and starts again only after the plug is removed. This also applies to
  OPD2413.

The evidence, the unresolved units and the tests are in the lab's `charging-verify.md`.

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
