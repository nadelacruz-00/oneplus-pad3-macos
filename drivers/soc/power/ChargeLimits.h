// SPDX-License-Identifier: GPL-2.0-only
// Origin: the current gear is a port of Oplus oplus_strategy_cgcl.c (cgcl_strategy_get_index,
// cgcl_strategy_get_data; Copyright (C) 2020-2021 Oplus, GPL-2.0-only), read in the public OPLUS v2 charger tree
// oplus/kernel/charger/v2/strategy/oplus_strategy_cgcl.c (HELLBOY017/kernel_oneplus_sm8250), not the SM8750 source.
// The limit values come from the OPD2415 16.0.1.302 OTA dtbo: overlays 03/07/08/12/14/15 (oplus,project-id 24976)
// carry the same values; 01/05/06 are 24926 (OPD2413). Evidence: ~/opd2415/evidence/charging-verify.md.
//
// Per-project limits of the fast paths (SUPERVOOC and PPS through the pumps). The charge model checks the entry
// gates before it opens a session; the pump session checks them again when a handshake re-enters and applies the
// current gears while it delivers. A project without a profile gets no pump session at all; the buck is the fail-safe
// floor. Temperatures are 0.1 C, SOC is 0.01 %, voltages mV.
#pragma once
#include <stdint.h>

namespace erhaipower::limits {
// One row of a cgcl table: the row is left upward when temp > heat (to heatNext) and downward when temp <= cool
// (to coolNext); value is the row's ceiling in the unit of the table.
struct GearRow { int16_t cool, heat; uint16_t value; uint8_t heatNext, coolNext; };
struct GearTable { const GearRow *rows; uint8_t count; };

// cgcl_strategy_init / cgcl_strategy_get_data: the row at session start is the first whose heat bound is not below
// the temperature; afterwards the row moves only on the transitions above (several rows upward in one sample, one
// row downward per changed sample, as in the vendor's loop).
struct Gear {
    int index = -1, temp = 0;

    void start(const GearTable &t, int now) {
        index = int(t.count) - 1;
        for (unsigned i = 0; i < t.count; i++)
            if (now <= t.rows[i].heat) { index = int(i); break; }
        temp = now;
    }
    unsigned update(const GearTable &t, int now) {
        if (!t.count) return 0;
        if (index < 0 || index >= int(t.count)) start(t, now);
        const int max = t.rows[t.count - 1].heat;
        // The vendor loop ends for any table whose next indices stay inside it; this bound only guards a broken one.
        for (unsigned guard = 0; now != temp && guard <= 2u * t.count; guard++) {
            const GearRow &row = t.rows[index];
            if (now > temp && now > row.heat) {
                index = row.heatNext < t.count ? row.heatNext : t.count - 1;
                const GearRow &next = t.rows[index];
                temp = now > next.heat && next.heat < max ? next.heat : now;
            } else if (now < temp && now <= row.cool) {
                index = row.coolNext < t.count ? row.coolNext : t.count - 1;
                const GearRow &next = t.rows[index];
                temp = now <= next.cool && next.cool > max ? next.heat : now;
            } else {
                temp = now;
            }
        }
        temp = now;
        return t.rows[index].value;
    }
};

struct Profile {
    unsigned project;
    // P1: oplus_vooc_is_allow_fast_chg's entry gates (sc8547a node vooc_low_temp, vooc_high_temp, vooc_high_soc,
    // vooc_normal_high_temp, vooc_warm_soc_thr, vooc_warm_vol_thr; pps_charge pps_warm_allow_soc/_vol are the same),
    // and no entry below the highest vooc_bad_volt (its check is off in stock: no vooc_bad_volt_check_support).
    bool entryGates;
    int lowTemp, highTemp;            // refused below lowTemp or above highTemp
    unsigned highSoc;                 // refused above, 0.01 %
    int warmTemp;                     // above it: refused at warmSoc or more, or at warmMv or more
    unsigned warmSoc;                 // 0.01 %
    int warmMv, badMv;                // refused below badMv
    // P1: the shell-temperature gears, driven by the battery temperature plus gearOffset (the port reads no shell
    // temperature: a lower-only proxy, not stock parity). SUPERVOOC values are bus current codes (100 mA), PPS
    // values bus mA; an empty table sets no ceiling.
    int gearOffset;
    GearTable svoocGears, ppsGears;
    GearTable ppsHot;                 // pps_strategy_batt_high_temp / _high_current, on the battery temperature itself
    bool pps;                         // PPS sessions allowed: the board's PPS limits are known
    // P3: the pump's time on one attachment, all sessions together; 0 none.
    uint64_t pumpBudgetMs;
    // The cell supervisor's stall re-arms per attachment; 0 unlimited.
    unsigned stallRearms;
};

// P3. Stock bounds a fast charge with oplus_spec,fastchg_timeout_time_init = <0x49b38> (301880) and the PPS
// session with pps_timeout_oplus = <30188>; neither unit is decoded. 301880 = 10 x 30188, so one duration read in
// 100 ms and 1 s ticks (8.39 h) fits both, but 10 ms ticks (50.3 min) or ms (5.0 min) are not excluded for the first.
// 45 min stays below every reading but the 5-minute one, which cannot be stock's (a stock SUPERVOOC charge of this
// 12140 mAh cell runs longer), and far below the ADSP chg-done-timer-ms (7.8 h). Shared by both projects: a pump
// session without any time bound is an inherited safety gap, not an OPD2415 difference.
static constexpr uint64_t kPumpBudgetMs = 45ull * 60 * 1000;

// OPD2413 (24926): the upstream behaviour (no entry gates or gears in the port), plus the shared time bound.
static constexpr Profile kOpd2413 = {
    24926, false, 0, 0, 0, 0, 0, 0, 0, 0, {nullptr, 0}, {nullptr, 0}, {nullptr, 0}, true, kPumpBudgetMs, 0,
};

// OPD2415 (24976), all six overlays alike (dtbo_15 lines 3029, 3337-3360, 3760-3784).
// /oplus,vooc oplus,general_strategy_data = <1 | 0 385 22 1 0 | 375 395 19 2 0 | 385 420 14 3 1 | 410 440 10 3 2>,
// temp_type 1 = shell temperature, values vooc_curr_table_type 3 levels. The level-to-current table is not in the
// source examined: a level is read as level x 61 / 19 codes, floored (level 19 is the 24926 maximum and pairs with
// its code 61, the port's ceiling), which gives less than level x 73 / 22 (the 24976 pair). Levels 22 and 19 are
// at the port's ceiling 61 anyway; 14 -> 44, 10 -> 32. Unverified.
static constexpr GearRow kOpd2415SvoocGears[] = {
    {0, 385, 61, 1, 0}, {375, 395, 61, 2, 0}, {385, 420, 44, 3, 1}, {410, 440, 32, 3, 2},
};
// /oplus,pps_charge oplus,temperature_strategy_data = <1 | 0 385 7300 1 0 | 375 405 5000 2 0 | 395 420 4000 3 1 |
// 410 430 3500 4 2 | 420 440 2000 4 3>, shell temperature. Whether these are bus or battery mA is not decoded
// (7300 is above curr_max_ma 5000, which suggests the battery side). Read as battery mA, the 2:1 bus ceiling is
// half: the reading that allows less current.
static constexpr GearRow kOpd2415PpsGears[] = {
    {0, 385, 3650, 1, 0}, {375, 405, 2500, 2, 0}, {395, 420, 2000, 3, 1}, {410, 430, 1750, 4, 2},
    {420, 440, 1000, 4, 3},
};
// pps_strategy_batt_high_temp = <410 420 430 400 410 420>, pps_strategy_high_current = <5000 5000 3000 5000 5000
// 5000>: by name 3000 mA above 43.0 C battery, back at 42.0 C (the rows at 41 and 42 C keep 5000). Bus mA here:
// the 5000 rows equal pps_strategy_normal_current and curr_max_ma, a bus value (read as battery mA, PPS would be
// held to 2.5 A bus at any temperature). Above 41.0 C battery the gear table above is lower anyway.
static constexpr GearRow kOpd2415PpsHot[] = {{0, 430, 5000, 1, 0}, {420, 430, 3000, 1, 0}};

static constexpr Profile kOpd2415 = {
    24976, true, 0, 500, 9000, 440, 5500, 4000, 3600,
    // The doc's interim proxy: stock's thresholds 1.0 C earlier on the battery temperature (the falling-side
    // boundaries become the rising ones: SUPERVOOC 44 from 38.5 C, 32 from 41.0 C; PPS from 37.5/39.5/41.0/42.0 C).
    10,
    {kOpd2415SvoocGears, uint8_t(sizeof kOpd2415SvoocGears / sizeof kOpd2415SvoocGears[0])},
    {kOpd2415PpsGears, uint8_t(sizeof kOpd2415PpsGears / sizeof kOpd2415PpsGears[0])},
    {kOpd2415PpsHot, uint8_t(sizeof kOpd2415PpsHot / sizeof kOpd2415PpsHot[0])},
    // PPS off: the OPD2415 variant (33 W or 55 W PPS, pps_ibat_over 7400 or 11400 mA) is unknown and the port's
    // PPS limits (5 A bus, 13.6 A battery) are those of neither (charging-verify.md P5, P8).
    false,
    kPumpBudgetMs,
    // Two re-arms cover two ADSP charge timeouts (7.8 h each); the stall cannot tell them from a conn-temp or
    // die-temp stop, so it does not retry without end.
    2,
};

// Which family of the OPD2415 overlays the tablet runs (boards/erhai/board.toml [power] stock_variant): 03/12/15 carry
// maxim_gauge, 07/08/14 (EU) an external bq27541 gauge, external_gauge_support on the pump node and other PPS power.
// Their SUPERVOOC values are the same, but the review makes identifying it a precondition for pump charging
// (charging-verify.md P2, P8): undeclared, OPD2415 gets no pump session of either kind.
enum Variant : unsigned { VariantUnknown = 0, VariantMaxim = 1, VariantBq27541 = 2 };

// The profile of a project (oplus,project-id, boards/erhai/board.toml [installer] project_id, which the installer
// checks against oplusboot.prjname) and its declared variant; nullptr: no pump session. OPD2413 has no variant.
constexpr const Profile *forProject(unsigned project, unsigned variant) {
    return project == 24926 ? &kOpd2413
        : project == 24976 && (variant == VariantMaxim || variant == VariantBq27541) ? &kOpd2415
        : nullptr;
}

enum Kind : uint8_t { Svooc, Pps };
// Why an entry is refused; None admits.
enum Refusal : uint8_t { None, NoProfile, NoPps, ColdOrHot, HighSoc, Warm, BadVoltage };

// The entry gates a session must pass when it opens and when a handshake re-enters.
inline Refusal entry(const Profile *p, Kind kind, unsigned soc, int temp, int mv) {
    if (!p) return NoProfile;
    if (kind == Pps && !p->pps) return NoPps;
    if (!p->entryGates) return None;
    if (temp < p->lowTemp || temp > p->highTemp) return ColdOrHot;
    if (soc > p->highSoc) return HighSoc;
    if (temp > p->warmTemp && (soc >= p->warmSoc || mv >= p->warmMv)) return Warm;
    if (mv < p->badMv) return BadVoltage;
    return None;
}
}
