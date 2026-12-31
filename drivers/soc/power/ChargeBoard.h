// SPDX-License-Identifier: BSD-2-Clause-Patent
// The numbers of a board's battery and charger. compile.py fills them from board.toml [power.cell], [power.wired] and
// [power.adsp_pump], which name their origin. Voltages are one cell's, temperatures 0.1 C. A row of nine is by temperature region: below,
// between and above tempBounds; the first and the last do not charge.
#pragma once

namespace erhaipower {
struct CellData {
    int series;                             // cells in series: the firmware takes the float voltage of all of them
    int capacityMah;
    int tempBounds[8];
    int fvMv[9], fullMv[9], rechargeMv[9];
    int fullMa, fullCount;                  // full after more than fullCount samples above fullMv at fullMa or less
    int unqualifiedFvMv, unqualifiedFullMv, unqualifiedRechargeMv, unqualifiedMa;   // a battery that fails authentication
    int overvoltageMv;
    int agedCycles[2], agedDropMv[2];       // every voltage goes down with the cycle count
    int ffcTempBounds[4];                   // FFC runs in the three regions between them
    int ffcSkipMv;                          // at 100 % and this voltage there is no FFC
    int ffcFvMv, ffcMa[2], ffcFullMv[2][3], ffcFullMa[2];   // by FFC step, then by region
};

// When a fast charge the charger firmware runs may start (AdspPump.h).
struct AdspPumpData {
    int tempMin, tempMax;
    int warmTemp, warmSoc, warmMv;          // above warmTemp only up to this charge and voltage
    int maxSoc;
};

struct WiredData {
    int gearMv, gearDropMv[9];
    int fccMa[2][4][9];                     // by BatteryLimit::Gear and ::Charger
};
}
