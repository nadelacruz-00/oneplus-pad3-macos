// SPDX-License-Identifier: BSD-2-Clause-Patent
// The battery current limit of a board without charge pumps: the stock table by battery voltage, charger and temperature
// region, at 5 V and at 9 V alike (oplus_chg_wired.c oplus_wired_current_set, oplus_chg_comm.c oplus_comm_calc_fcc_gear).
#pragma once
#include "ChargeCell.h"
#include "ChargeFacts.h"

namespace erhaipower {
struct BatteryLimit {
    enum Gear : uint8_t { Low, High };
    enum Charger : uint8_t { Other, Sdp, Cdp, Fast };   // Fast: PD or QC; Other: DCP or unknown
    Gear gear = Low;
    int8_t region = -1;                                 // of the last decision, -1 without a source

    static bool ppsCell(int, int, int) { return false; }
    // Written back once no limit is wanted: the firmware refuses more than its maximum, and what it reads back as its
    // limit is a constant.
    static uint32_t firmwareUA(const Facts &f) { return f.battery.fccMaxKnown ? f.battery.fccMaxUA : f.battery.fccUA; }

    template <class Model> uint32_t ua(const Model &m, const Facts &f) {
        const Cell &c = m.cell;
        const uint32_t type = f.usb.adapterType;        // USB property 7 (ChargeFacts.h)
        const Charger charger = m.supply.raisedPath() || (type >= 6 && type <= 8) ? Fast :
            type == 1 ? Sdp : type == 3 ? Cdp : Other;
        // The high gear is left lower than it is entered, unless the region changed.
        const bool stay = gear == High && c.tempRegion == region;
        gear = m.sample.mv >= kWired.gearMv - (stay ? kWired.gearDropMv[c.tempRegion] : 0) ? High : Low;
        region = int8_t(c.tempRegion);
        const int ma = kWired.fccMa[gear][charger][c.tempRegion];
        return uint32_t(c.fccMa && c.fccMa < ma ? c.fccMa : ma) * 1000;
    }
};
}
