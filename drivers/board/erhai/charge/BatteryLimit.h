// SPDX-License-Identifier: BSD-2-Clause-Patent
// The battery current limit of a board with charge pumps, outside a PPS session: the cell supervisor's own vote, else on
// the raised input the cell envelope (qcom_battmgr_pd_fcc of qcom_battmgr.c at yzddmr6/linux-sm8750@923afcd8b90b), not
// during a pump tail.
#pragma once
#include "ChargeCell.h"
#include "ChargeEnvelope.h"
#include "ChargeFacts.h"

namespace erhaipower {
struct BatteryLimit {
    static const envelope::Step *step(int soc, int temp, int mv) { return envelope::entry(soc, temp < 0 ? -1 : temp, mv); }
    // PPS may charge this cell.
    static bool ppsCell(int soc, int temp, int mv) { return step(soc, temp, mv); }
    // Written back once no limit is wanted.
    static uint32_t firmwareUA(const Facts &f) { return f.battery.fccUA; }

    // 0: no limit but the firmware's.
    template <class Model> static uint32_t ua(const Model &m, const Facts &f) {
        const Cell &c = m.cell;
        if (c.normalFvMv && c.fccMa) return uint32_t(c.fccMa) * 1000;
        if (!m.raised(f) || m.held || !m.sample.qualified || !f.battery.fccMaxKnown ||
            (c.phase != Cell::Off && c.phase != Cell::Normal) || m.supply.pump.tail) return 0;
        const envelope::Step *s = step(m.sample.soc, m.sample.temp, m.sample.mv);
        if (!s) return 0;
        const uint32_t curve = uint32_t(s->ma) * 2000;
        return curve < f.battery.fccMaxUA ? curve : f.battery.fccMaxUA;
    }
};
}
