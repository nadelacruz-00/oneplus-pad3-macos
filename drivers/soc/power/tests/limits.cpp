// SPDX-License-Identifier: GPL-2.0-only
// The fast-path limits of ChargeLimits.h: the project table, the entry gates at their boundaries, the cgcl gear
// transitions of the OPD2415 tables (dtbo_15 /oplus,vooc general_strategy_data and /oplus,pps_charge
// temperature_strategy_data, pps_strategy_batt_high_temp) and the shape of every table. Build:
// c++ -std=c++17 -fsanitize=address,undefined -I.. limits.cpp
#include "ChargeLimits.h"
#include <assert.h>
#include <stdio.h>
#include <initializer_list>
#include <tuple>
#include <utility>
using namespace erhaipower::limits;

// The values a gear passes through for a sequence of temperatures (a fresh gear starts at the first).
static bool walk(const GearTable &t, std::initializer_list<std::pair<int, unsigned>> steps) {
    Gear g;
    for (const auto &[temp, value] : steps)
        if (g.update(t, temp) != value) {
            printf("  at %d: %u, expected %u\n", temp, t.rows[g.index].value, value);
            return false;
        }
    return true;
}

int main() {
    // The project table: the ids the installer checks against oplusboot.prjname; any other id has no pump. OPD2415
    // has a profile only with a declared variant (board.toml [power] stock_variant); OPD2413 has none to declare.
    for (unsigned v : {0u, 1u, 2u, 3u}) assert(forProject(24926, v) == &kOpd2413);
    assert(!forProject(24976, VariantUnknown) && !forProject(24976, 3));
    assert(forProject(24976, VariantMaxim) == &kOpd2415 && forProject(24976, VariantBq27541) == &kOpd2415);
    assert(!forProject(0, 1) && !forProject(24924, 1) && !forProject(24974, 1));

    // No profile: no entry of either kind.
    assert(entry(nullptr, Svooc, 5000, 250, 4000) == NoProfile && entry(nullptr, Pps, 5000, 250, 4000) == NoProfile);

    // OPD2413 keeps the upstream behaviour: none of the OPD2415 gates.
    for (const auto &[soc, temp, mv] : {std::tuple{10000u, 509, 4000}, std::tuple{5000u, -50, 4000},
                                        std::tuple{9500u, 460, 4200}, std::tuple{5000u, 250, 3000}}) {
        assert(entry(&kOpd2413, Svooc, soc, temp, mv) == None && entry(&kOpd2413, Pps, soc, temp, mv) == None);
    }

    // OPD2415, each gate at its boundary, on the shell proxy (battery + shellOffset 1.0 C) except the cold gate
    // (vooc_high_temp 500 and vooc_low_temp 0: refused above and below; vooc_high_soc 90 in 0.01 %; above
    // vooc_normal_high_temp 440 refused at SOC >= 55 % or vbat >= 4000 mV; below the highest vooc_bad_volt, 3600 mV).
    const Profile *p = &kOpd2415;
    assert(p->shellOffset == 10 && p->warmHyst == 20 && p->battTempHyst == 20 && p->warmTemp == 440 && p->badMv == 3600);
    assert(kOpd2413.warmHyst == 0 && kOpd2413.battTempHyst == 0 && kOpd2413.pps && kOpd2413.pumpBudgetMs == kPumpBudgetMs);
    // (3900 mV: above 43.0 C battery, 4000 mV is already the warm gate)
    assert(entry(p, Svooc, 5000, 490, 3900) == None && entry(p, Svooc, 5000, 491, 3900) == ColdOrHot);
    assert(entry(p, Svooc, 5000, 490, 4000) == Warm);
    // The cold gate on the battery itself: the proxy would admit a battery at -0.1 C.
    assert(entry(p, Svooc, 5000, 0, 4000) == None && entry(p, Svooc, 5000, -1, 4000) == ColdOrHot);
    assert(entry(p, Svooc, 9000, 250, 4000) == None && entry(p, Svooc, 9001, 250, 4000) == HighSoc);
    assert(entry(p, Svooc, 8000, 430, 4100) == None);                 // the warm band starts above 44.0 C shell
    assert(entry(p, Svooc, 5499, 431, 3999) == None);
    assert(entry(p, Svooc, 5500, 431, 3999) == Warm && entry(p, Svooc, 5499, 431, 4000) == Warm);
    // Battery 43.1 C and 49.1 C: inside the stock gates on the battery, outside on the shell proxy.
    assert(entry(p, Svooc, 6000, 431, 4050) == Warm && entry(p, Svooc, 5000, 491, 3900) == ColdOrHot);
    assert(entry(p, Svooc, 5000, 250, 3600) == None && entry(p, Svooc, 5000, 250, 3599) == BadVoltage);

    // The warm state of a plug-in: once the shell proxy was above 44.0 C the warm threshold is 42.0 C (stock
    // VOOC_TEMP_RANGE_THD, assumed 2.0 C); after a warm full any entry at or above 44.0 C - max(that, BATT_TEMP_HYST,
    // assumed 2.0 C) is refused, whatever SOC and voltage (stock releases WARM_FULL_VOTER below it, strictly).
    assert(warmSeen(p, 430) == 0 && warmSeen(p, 431) == WarmLowered && warmSeen(&kOpd2413, 600) == 0);
    assert(warmSeen(nullptr, 600) == 0);
    assert(warmBar(p, 0) == 440 && warmBar(p, WarmLowered) == 420 && warmBar(p, WarmFull) == 420);
    assert(entry(p, Svooc, 6000, 430, 4050, WarmLowered) == Warm && entry(p, Svooc, 6000, 411, 4050, WarmLowered) == Warm);
    assert(entry(p, Svooc, 6000, 410, 4050, WarmLowered) == None);
    assert(entry(p, Svooc, 5000, 431, 3900, WarmLowered) == None);    // the SOC and voltage conditions still apply
    assert(warmFullBar(p) == 420);
    assert(entry(p, Svooc, 5000, 410, 3900, WarmFull) == Warm && entry(p, Svooc, 5000, 409, 3900, WarmFull) == None);
    {   // the larger of the two hystereses governs the release
        Profile wide = kOpd2415, narrow = kOpd2415;
        wide.battTempHyst = 30; narrow.battTempHyst = 10;
        assert(warmFullBar(&wide) == 410 && warmFullBar(&narrow) == 420);
        assert(entry(&wide, Svooc, 5000, 400, 3900, WarmFull) == Warm && entry(&wide, Svooc, 5000, 399, 3900, WarmFull) == None);
        assert(entry(&narrow, Svooc, 5000, 410, 3900, WarmFull) == Warm && entry(&narrow, Svooc, 5000, 409, 3900, WarmFull) == None);
        // WarmLowered alone keeps the strict lowered threshold and its SOC and voltage conditions.
        assert(entry(&wide, Svooc, 6000, 410, 4050, WarmLowered) == None);
    }
    for (uint8_t w : {uint8_t(0), uint8_t(WarmLowered), uint8_t(WarmLowered | WarmFull)})
        assert(entry(&kOpd2413, Svooc, 9500, 460, 4200, w) == None);
    // PPS: off on OPD2415 until its PPS power class is known; the gates are the same once it is.
    assert(entry(p, Pps, 5000, 250, 4000) == NoPps);
    Profile pps = kOpd2415;
    pps.pps = true;
    assert(entry(&pps, Pps, 5000, 250, 4000) == None && entry(&pps, Pps, 5500, 431, 3999) == Warm);
    assert(entry(&pps, Pps, 9001, 250, 4000) == HighSoc && entry(&pps, Pps, 5000, 491, 3900) == ColdOrHot);
    assert(entry(&pps, Pps, 6000, 411, 4050, WarmLowered) == Warm);

    // Every table: next indices inside it, cool below heat, ceilings never rising with the row.
    for (const GearTable *t : {&kOpd2415.svoocGears, &kOpd2415.ppsGears, &kOpd2415.ppsHot}) {
        assert(t->count >= 2);
        for (unsigned i = 0; i < t->count; i++) {
            const GearRow &r = t->rows[i];
            assert(r.heatNext < t->count && r.coolNext < t->count && r.cool < r.heat);
            assert(r.heatNext >= i && r.coolNext <= i);
            if (i) assert(r.value <= t->rows[i - 1].value);
        }
    }
    // SUPERVOOC levels 22/19/14/10 through svooc_2_0_curr_table (11000/9500/7000/5500 battery mA), halved on the bus
    // and floored to 100 mA codes; all below the port's ceiling 61.
    {
        static const unsigned codes[] = {55, 47, 35, 27};
        assert(kOpd2415.svoocGears.count == 4);
        for (unsigned i = 0; i < 4; i++) assert(kOpd2415.svoocGears.rows[i].value == codes[i] && codes[i] <= 61);
    }
    assert(!kOpd2413.svoocGears.count && !kOpd2413.ppsGears.count && !kOpd2413.ppsHot.count);

    // SUPERVOOC gear (stock temperatures; the session uses the shell proxy). Rising: 55 to 38.5, 47 above 38.5
    // (level 19), 35 above 39.5 (level 14), 27 above 42.0 (level 10). Falling: 35 at 41.0, 47 at 38.5, 55 at 37.5.
    // Equality stays.
    const GearTable &sv = kOpd2415.svoocGears;
    assert(walk(sv, {{300, 55}, {385, 55}, {386, 47}, {395, 47}, {396, 35}, {420, 35}, {421, 27}, {500, 27}}));
    assert(walk(sv, {{450, 27}, {411, 27}, {410, 35}, {386, 35}, {385, 47}, {376, 47}, {375, 55}}));
    // Several rows up in one sample (the vendor loop), one row down per changed sample (also the vendor loop: a
    // fall of several rows is taken one row per new temperature, an unchanged one moves nothing).
    assert(walk(sv, {{300, 55}, {430, 27}}));
    assert(walk(sv, {{450, 27}, {300, 35}, {300, 35}, {299, 47}, {298, 55}}));
    // The start: the first row whose heat bound is not below the temperature, the last above all of them.
    Gear g;
    g.start(sv, 386);
    assert(g.index == 1);
    g.start(sv, 441);
    assert(g.index == 3);
    // With the offset: battery 37.6 C is 38.6 C to the table (47), battery 38.6 C is 39.6 C (35), 41.1 C is 42.1 C (27).
    assert(walk(sv, {{shellTemp(p, 375), 55}, {shellTemp(p, 376), 47}, {shellTemp(p, 386), 35}, {shellTemp(p, 411), 27}}));

    // PPS gear, bus mA (half the table's values): 3650 to 38.5, 2500 above 38.5, 2000 above 40.5, 1750 above 42.0,
    // 1000 above 43.0; falling 1750 at 42.0, 2000 at 41.0, 2500 at 39.5, 3650 at 37.5.
    const GearTable &pg = kOpd2415.ppsGears;
    assert(walk(pg, {{250, 3650}, {386, 2500}, {406, 2000}, {421, 1750}, {431, 1000}, {450, 1000}}));
    assert(walk(pg, {{450, 1000}, {421, 1000}, {420, 1750}, {410, 2000}, {395, 2500}, {376, 2500}, {375, 3650}}));
    // PPS battery high temperature (bus mA): 3000 above 43.0 C, 5000 again at 42.0 C.
    const GearTable &hot = kOpd2415.ppsHot;
    assert(walk(hot, {{250, 5000}, {430, 5000}, {431, 3000}, {425, 3000}, {421, 3000}, {420, 5000}}));

    // A broken table (a next index outside it) cannot loop or index out of it.
    static const GearRow broken[] = {{0, 100, 9, 7, 0}, {50, 200, 8, 9, 9}};
    Gear b, c;
    assert(b.update({broken, 2}, 300) == 8 && b.update({broken, 2}, 10) == 8 && b.index == 1);
    assert(c.update({broken, 2}, 50) == 9 && c.update({broken, 2}, 150) == 8 && c.index == 1);

    // P3: the shared bound is below the 10 ms reading of fastchg_timeout_time_init (3018.8 s) and the ADSP 7.8 h.
    assert(kPumpBudgetMs < 3018800 && kOpd2413.pumpBudgetMs == kPumpBudgetMs && kOpd2415.pumpBudgetMs == kPumpBudgetMs);
    // The stall re-arm cap is per project, declared variant or not.
    assert(stallRearmsFor(24976) == 2 && stallRearmsFor(24926) == 0 && stallRearmsFor(0) == 0);
    puts("PASS: project table, OPD2413 without gates, OPD2415 entry gates at each boundary, PPS off on OPD2415, "
         "shell proxy, warm state, table shape, SUPERVOOC/PPS gears rising, falling and multi-row, start rows, offset, "
         "broken table, budget, stall cap per project");
}
