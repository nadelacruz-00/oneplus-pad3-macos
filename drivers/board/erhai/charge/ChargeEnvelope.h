// SPDX-License-Identifier: GPL-2.0-only
// Origin: yzddmr6/linux-sm8750@923afcd8b90b809a1a2925408b03434fe92df3ce
// drivers/power/supply/erhai_cell_envelope.h and erhai_charge_curve.h
// (erhai_curve_select, erhai_curve_start, erhai_cell_cv, erhai_cell_entry).
// Cell data: OnePlusOSS sm8750 cc463675855a, oplus-chg-erhai-common.dtsi
// svooc_charge_strategy, with the 80 W rows of the project 24976 overlay of
// the stock dtbo (OPD2413 C.34, OPD2415 16.0.1.302): the 24924/24926 projects
// run the same cell, pumps and gauge and stop at 67 W.
// soc_range upper bounds are inclusive, temp_range bounds exclusive; above
// the last SOC boundary the last curve applies until the physical CV.
// Temperatures are in 0.1 C, currents are bus mA before adapter limits.
#pragma once
#include <stdint.h>

namespace erhaipower::envelope {
struct Step { uint16_t mv, ma; bool last; };
struct Curve { const Step *steps; uint8_t count; };
#define ERHAI_CURVE(rows) { rows, uint8_t(sizeof(rows) / sizeof(rows[0])) }

static const Step little_cold_soc20[] = {
    {4150, 3800, 0}, {4150, 3500, 0}, {4150, 3000, 0}, {4510, 2600, 0},
    {4510, 2500, 0}, {4510, 2000, 0}, {4510, 1500, 0}, {4520, 1000, 1},
};
static const Step cool_soc20[] = {
    {4150, 4800, 0}, {4150, 4500, 0}, {4150, 4000, 0}, {4150, 3500, 0}, {4150, 3000, 0},
    {4200, 2900, 0}, {4535, 2500, 0}, {4535, 2000, 0}, {4535, 1500, 0}, {4545, 1000, 1},
};
// 24976 sc8547a@6F svooc_charge_strategy: its 0_to_50 and 0_to_50_mid
// little_cool_high and normal_low, and 0_to_50_high normal_low, start 4050/73.
static const Step little_cool_high_soc20[] = {
    {4050, 7300, 0}, {4230, 6100, 0}, {4230, 5000, 0}, {4230, 4000, 0}, {4380, 3900, 0},
    {4380, 3500, 0}, {4380, 3000, 0}, {4535, 2900, 0}, {4535, 2500, 0}, {4535, 2000, 0},
    {4535, 1500, 0}, {4545, 1000, 1},
};
static const Step normal_high_soc20[] = {
    {4200, 6100, 0}, {4200, 6000, 0}, {4200, 5000, 0}, {4230, 4800, 0}, {4230, 4500, 0},
    {4230, 4000, 0}, {4380, 3900, 0}, {4380, 3500, 0}, {4380, 3000, 0}, {4535, 2900, 0},
    {4535, 2500, 0}, {4535, 2000, 0}, {4535, 1500, 0}, {4545, 1400, 1},
};
static const Step warm_soc20[] = {
    {4120, 3200, 0}, {4120, 3000, 0}, {4120, 2500, 0}, {4120, 2000, 0}, {4120, 1500, 0},
    {4130, 1000, 1},
};
static const Step little_cold_soc55[] = {{4510, 2000, 0}, {4510, 1500, 0}, {4520, 1000, 1}};
static const Step cool_soc55[] = {{4535, 2500, 0}, {4535, 2000, 0}, {4535, 1500, 0}, {4545, 1000, 1}};
static const Step little_cool_soc55[] = {
    {4150, 4000, 0}, {4150, 3500, 0}, {4150, 3000, 0}, {4200, 2900, 0},
    {4535, 2500, 0}, {4535, 2000, 0}, {4535, 1500, 0}, {4545, 1000, 1},
};
static const Step little_cool_high_soc55[] = {
    {4230, 4000, 0}, {4380, 3900, 0}, {4380, 3500, 0}, {4380, 3000, 0}, {4535, 2900, 0},
    {4535, 2500, 0}, {4535, 2000, 0}, {4535, 1500, 0}, {4545, 1000, 1},
};
static const Step little_cold_soc75[] = {{4510, 1500, 0}, {4520, 1000, 1}};
static const Step cool_soc75[] = {{4535, 1500, 0}, {4545, 1000, 1}};
static const Step little_cool_high_soc75[] = {
    {4380, 3000, 0}, {4535, 2900, 0}, {4535, 2500, 0}, {4535, 2000, 0}, {4535, 1500, 0},
    {4545, 1000, 1},
};
static const Step normal_high_soc75[] = {
    {4380, 3500, 0}, {4380, 3000, 0}, {4535, 2900, 0}, {4535, 2500, 0}, {4535, 2000, 0},
    {4535, 1500, 0}, {4545, 1400, 1},
};
static const Step warm_soc75[] = {{4130, 1000, 1}};
static const Step little_cold_soc85[] = {{4520, 1000, 1}};
static const Step little_cool_soc85[] = {{4535, 2000, 0}, {4535, 1500, 0}, {4545, 1000, 1}};
static const Step normal_high_soc85[] = {
    {4380, 3000, 0}, {4535, 2900, 0}, {4535, 2500, 0}, {4535, 2000, 0}, {4535, 1500, 0},
    {4545, 1400, 1},
};
static const Step cool_soc90[] = {{4545, 1000, 1}};

// The stock rows for a higher SOC are the same ladder from a later step, chosen by the SOC at plug-in. From 21 to 35 C
// every SOC starts at the top here: the voltage finds the step within seconds, and a charge from 35 % climbs the same
// ladder (4.5 A at 60 % on the tablet, where the stock row for a plug-in there gives 3 A). Above that the heat of the
// higher current would take the cell to 44 C and end the charge early.
static const Curve curves[6][7] = {
    {ERHAI_CURVE(little_cold_soc20), ERHAI_CURVE(cool_soc20), ERHAI_CURVE(cool_soc20),
     ERHAI_CURVE(little_cool_high_soc20), ERHAI_CURVE(little_cool_high_soc20),
     ERHAI_CURVE(normal_high_soc20), ERHAI_CURVE(warm_soc20)},
    {ERHAI_CURVE(little_cold_soc20), ERHAI_CURVE(cool_soc20), ERHAI_CURVE(cool_soc20),
     ERHAI_CURVE(little_cool_high_soc20), ERHAI_CURVE(little_cool_high_soc20),
     ERHAI_CURVE(normal_high_soc20), ERHAI_CURVE(warm_soc20)},
    {ERHAI_CURVE(little_cold_soc55), ERHAI_CURVE(cool_soc55), ERHAI_CURVE(little_cool_soc55),
     ERHAI_CURVE(little_cool_high_soc55), ERHAI_CURVE(little_cool_high_soc20),
     ERHAI_CURVE(normal_high_soc20), ERHAI_CURVE(warm_soc20)},
    {ERHAI_CURVE(little_cold_soc75), ERHAI_CURVE(cool_soc75), ERHAI_CURVE(cool_soc55),
     ERHAI_CURVE(little_cool_high_soc75), ERHAI_CURVE(little_cool_high_soc20),
     ERHAI_CURVE(normal_high_soc75), ERHAI_CURVE(warm_soc75)},
    {ERHAI_CURVE(little_cold_soc85), ERHAI_CURVE(cool_soc75), ERHAI_CURVE(little_cool_soc85),
     ERHAI_CURVE(cool_soc55), ERHAI_CURVE(little_cool_high_soc20), ERHAI_CURVE(normal_high_soc85),
     ERHAI_CURVE(warm_soc75)},
    {ERHAI_CURVE(little_cold_soc85), ERHAI_CURVE(cool_soc90), ERHAI_CURVE(cool_soc75),
     ERHAI_CURVE(little_cool_soc85), ERHAI_CURVE(little_cool_high_soc20), ERHAI_CURVE(cool_soc55),
     ERHAI_CURVE(warm_soc75)},
};
#undef ERHAI_CURVE

inline const Curve *select(int soc, int temp) {
    static const int socEnd[] = {20, 35, 55, 75, 85, 90};
    static const int tempEnd[] = {50, 120, 160, 210, 350, 440, 510};
    unsigned s, t;
    if (soc < 0 || soc > 100 || temp < 0) return nullptr;
    for (s = 0; s + 1 < 6; s++)
        if (soc <= socEnd[s]) break;
    for (t = 0; t < 7; t++)
        if (temp < tempEnd[t]) break;
    if (t == 7) return nullptr;
    return &curves[s][t];
}

// SUPERVOOC also accepts equality with the step voltage.
inline unsigned start(const Curve *curve, int mv) {
    unsigned i;
    for (i = 0; i + 1 < curve->count; i++)
        if (mv <= curve->steps[i].mv) break;
    return i;
}

// The most the cell may draw at this SOC and voltage, at any temperature.
inline unsigned mostMa(int soc, int mv) {
    unsigned most = 0;
    for (int temp = 0; const Curve *curve = select(soc, temp); temp += 10) {
        const unsigned ma = curve->steps[start(curve, mv)].ma;
        if (ma > most) most = ma;
    }
    return most;
}

// oplus_spec,full_voltage: the sustained (second) threshold per region.
inline int cellCv(int temp) {
    if (temp >= 440) return 4130;
    if (temp < 50) return 4520;
    if (temp >= 210 && temp < 350) return 4550;
    return 4545;
}

// The board table encodes 2:1 bus mA; other converters apply the matching
// battery-side limit regardless of the negotiated voltage.
inline const Step *entry(int soc, int temp, int mv) {
    const Curve *curve = select(soc, temp);
    if (!curve || mv <= 0 || mv >= cellCv(temp)) return nullptr;
    return &curve->steps[start(curve, mv)];
}

// The battery curve a SUPERVOOC adapter asks for (ASK_BAT_MODEL): six 7-bit
// rows sent last row first. Origin: the same commit,
// drivers/power/supply/sc8547a.c svooc_batt_sys_curve, from
// oplus-chg-erhai-common.dtsi svooc_batt_sys_curve.
static const uint8_t svoocBattSys[6][7] = {
    {0, 1, 0, 1, 0, 0, 0},   // 4000 mA
    {1, 1, 1, 1, 0, 0, 0},   // 4604 mV
    {0, 0, 1, 1, 0, 1, 0},   // 2600 mA
    {1, 1, 1, 1, 0, 0, 0},   // 4604 mV
    {0, 0, 0, 1, 0, 1, 1},   // 1100 mA
    {1, 1, 1, 1, 0, 0, 0},   // 4604 mV
};

// SUPERVOOC low-current full. Origin: the same commit,
// drivers/power/supply/erhai_svooc_lcf.h (derived from Oplus
// oplus_strategy_low_curr_full.c, OnePlus cc463675855a), domestic
// erhai-common.dtsi svooc_lcf_strategy (24924/24926), with jiffies replaced
// by milliseconds. Positive ma charges the cell; the exit/alarm column is
// not consulted by the vendor's decision.
struct SvoocLcf {
    int region = 0, previous = 0;
    unsigned tempCount = 0, fullCount = 0;
    uint64_t next = 0;

    static int regionOf(int temp) {
        static const int bounds[] = {0, 50, 120, 160, 210, 380, 440};
        for (unsigned i = 0; i + 1 < 7; i++)
            if (temp >= bounds[i] && temp < bounds[i + 1]) return int(i);
        return 6;
    }
    void start(int temp, uint64_t now) {
        *this = {};
        region = regionOf(temp);
        previous = 6;
        next = now + 1000;   // VOOC_CURR_EVENT_TIME
    }
    bool update(int temp, int mv, int ma, uint64_t now) {
        static const struct { int ma, mv; } rows[6][5] = {
            {{600, 4520}, {575, 4510}, {550, 4500}, {525, 4490}, {500, 4480}},
            {{1750, 4545}, {1700, 4540}, {1650, 4525}, {1550, 4515}, {1450, 4505}},
            {{1750, 4545}, {1700, 4540}, {1600, 4525}, {1500, 4515}, {1350, 4505}},
            {{1950, 4545}, {1900, 4540}, {1800, 4525}, {1700, 4515}, {1550, 4505}},
            {{1950, 4545}, {1900, 4540}, {1800, 4525}, {1700, 4515}, {1550, 4505}},
            {{2600, 4540}, {2400, 4510}, {2000, 4500}, {1500, 4490}, {1000, 4480}},
        };
        bool low = false;
        if (now < next) return false;
        next = now + 1000;
        const int r = regionOf(temp);
        // Preserve the stock two observations of a changed region.
        if (r != previous && ++tempCount >= 2) {
            previous = region = r;
            tempCount = 0;
        }
        if (region >= 6) return false;
        for (unsigned i = 0; i < 5; i++)
            if (ma <= rows[region][i].ma && mv >= rows[region][i].mv) {
                low = true;
                break;
            }
        if (!low) fullCount = 0;
        else if (++fullCount > 6) {
            fullCount = 0;
            return true;
        }
        return false;
    }
};

// The PPS temperature ranges. Origin: the same commit,
// drivers/power/supply/erhai_charge_curve.h erhai_curve_temp_region and
// erhai_curve_temp (from Oplus oplus_chg_pps.c, OnePlus cc463675855a).
// tempRegion is the temperature column of select(); 7 is above the table.
static constexpr unsigned kTempWarm = 6;   // 44-51 C
inline unsigned tempRegion(int temp) {
    static const int tempEnd[] = {50, 120, 160, 210, 350, 440, 510};
    unsigned i;
    for (i = 0; i < 7; i++)
        if (temp < tempEnd[i]) break;
    return i;
}
// A range is left on the second sample beyond its boundary. The first such
// sample moves that boundary one degree back into the range, and entering a
// range moves the boundary just crossed one degree into the range that was
// left; the other boundary keeps its table value. dir is how the range was
// entered (+1 from below, -1 from above, 0 at session entry) and pending the
// direction counted so far. Returns the temperature that selects the curve;
// the caller still applies the live temperature's tighter limits at once.
inline int curveTemp(int last, int temp, int *dir, int *pending, unsigned *samples) {
    static const int tempEnd[] = {50, 120, 160, 210, 350, 440, 510};
    const unsigned cur = tempRegion(last);
    // Outside the table the live temperature ends the session anyway.
    if (cur == 7) return temp;
    int step = 0;
    if (cur && temp < tempEnd[cur - 1] + (*pending < 0 ? 10 : *dir > 0 ? -10 : 0))
        step = -1;
    else if (temp >= tempEnd[cur] + (*pending > 0 ? -10 : *dir < 0 ? 10 : 0))
        step = 1;
    if (!step) return last;
    if (*pending != step) {
        *pending = step;
        *samples = 0;
    }
    if (++*samples < 2) return last;
    *pending = 0;
    *samples = 0;
    *dir = step;
    // A sample just inside the moved boundary still enters the next range.
    return step > 0 ? (temp > tempEnd[cur] ? temp : tempEnd[cur])
                    : (temp < tempEnd[cur - 1] - 1 ? temp : tempEnd[cur - 1] - 1);
}
}
