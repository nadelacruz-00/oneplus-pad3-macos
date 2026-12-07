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

    // OPD2415, each gate at its boundary (vooc_high_temp 500 and vooc_low_temp 0: refused above and below;
    // vooc_high_soc 90 in 0.01 %; above vooc_normal_high_temp 440 refused at SOC >= 55 % or vbat >= 4000 mV;
    // below the highest vooc_bad_volt, 3600 mV).
    const Profile *p = &kOpd2415;
    // (3900 mV: above 44.0 C, 4000 mV is already the warm gate)
    assert(entry(p, Svooc, 5000, 500, 3900) == None && entry(p, Svooc, 5000, 501, 3900) == ColdOrHot);
    assert(entry(p, Svooc, 5000, 500, 4000) == Warm);
    assert(entry(p, Svooc, 5000, 0, 4000) == None && entry(p, Svooc, 5000, -1, 4000) == ColdOrHot);
    assert(entry(p, Svooc, 9000, 250, 4000) == None && entry(p, Svooc, 9001, 250, 4000) == HighSoc);
    assert(entry(p, Svooc, 8000, 440, 4100) == None);                 // the warm band starts above 44.0 C
    assert(entry(p, Svooc, 5499, 441, 3999) == None);
    assert(entry(p, Svooc, 5500, 441, 3999) == Warm && entry(p, Svooc, 5499, 441, 4000) == Warm);
    assert(entry(p, Svooc, 5000, 250, 3600) == None && entry(p, Svooc, 5000, 250, 3599) == BadVoltage);
    // PPS: off on OPD2415 until its PPS power class is known; the gates are the same once it is.
    assert(entry(p, Pps, 5000, 250, 4000) == NoPps);
    Profile pps = kOpd2415;
    pps.pps = true;
    assert(entry(&pps, Pps, 5000, 250, 4000) == None && entry(&pps, Pps, 5500, 441, 3999) == Warm);
    assert(entry(&pps, Pps, 9001, 250, 4000) == HighSoc && entry(&pps, Pps, 5000, 501, 3900) == ColdOrHot);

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
    for (unsigned i = 0; i < kOpd2415.svoocGears.count; i++) assert(kOpd2415.svoocGears.rows[i].value <= 61);
    assert(!kOpd2413.svoocGears.count && !kOpd2413.ppsGears.count && !kOpd2413.ppsHot.count);

    // SUPERVOOC gear (stock temperatures; the session adds gearOffset). Rising: 61 to 38.5, 61 above 38.5 (level
    // 19), 44 above 39.5 (level 14), 32 above 42.0 (level 10). Falling: 44 at 41.0, 61 at 38.5. Equality stays.
    const GearTable &sv = kOpd2415.svoocGears;
    assert(walk(sv, {{300, 61}, {385, 61}, {386, 61}, {395, 61}, {396, 44}, {420, 44}, {421, 32}, {500, 32}}));
    assert(walk(sv, {{450, 32}, {411, 32}, {410, 44}, {386, 44}, {385, 61}, {376, 61}, {375, 61}}));
    // Several rows up in one sample (the vendor loop), one row down per changed sample (also the vendor loop: a
    // fall of several rows is taken one row per new temperature, an unchanged one moves nothing).
    assert(walk(sv, {{300, 61}, {430, 32}}));
    assert(walk(sv, {{450, 32}, {300, 44}, {300, 44}, {299, 61}}));
    // The start: the first row whose heat bound is not below the temperature, the last above all of them.
    Gear g;
    g.start(sv, 386);
    assert(g.index == 1);
    g.start(sv, 441);
    assert(g.index == 3);
    // With the offset: battery 38.6 C is 39.6 C to the table, so code 44 from battery 38.6 C (doc P1: from 38.5).
    assert(walk(sv, {{375 + kOpd2415.gearOffset, 61}, {386 + kOpd2415.gearOffset, 44}, {411 + kOpd2415.gearOffset, 32}}));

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
    assert(kOpd2415.stallRearms == 2 && kOpd2413.stallRearms == 0);
    puts("PASS: project table, OPD2413 without gates, OPD2415 entry gates at each boundary, PPS off on OPD2415, "
         "table shape, SUPERVOOC/PPS gears rising, falling and multi-row, start rows, offset, broken table, budget");
}
