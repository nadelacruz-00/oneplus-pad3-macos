// SPDX-License-Identifier: BSD-2-Clause-Patent
// What the charging model does on a board without charge pumps and with cells in series (board.toml beside this file).
#include "WiredSim.h"
#include "PowerSourceMap.h"
#include <initializer_list>
using namespace erhaipower;

static void limitByCharger() {
    const struct { uint32_t type; uint32_t ua; } low[] = {{0, 1003000}, {2, 1003000}, {1, 403000}, {3, 803000}, {7, 2003000}};
    for (const auto &c : low) {
        WiredSim s(c.type, 250, 4000);           // at 5 V too
        assert(s.f.usb.vbusUV == 5000000 && s.is(Fcc, c.ua) && s.is(ChgEn, 1));
    }
    // A raised contract is PD's row whatever BC1.2 said.
    WiredSim s(0, 250, 4000);
    s.pd(3000); s.samples(1);
    assert(s.is(Pdo, 9000) && s.is(Icl, 2500000) && s.is(Fcc, 2003000));
}

static void limitByVoltage() {
    WiredSim s(7, 250, 4199);
    assert(s.is(Fcc, 2003000));
    s.f.battery.mv = 4200; s.samples(1);
    assert(s.is(Fcc, 1503000));
    s.f.battery.mv = 4150; s.samples(1);         // left 50 mV lower than entered
    assert(s.is(Fcc, 1503000));
    s.f.battery.mv = 4149; s.samples(1);
    assert(s.is(Fcc, 2003000));
    s.f.battery.mv = 4200; s.samples(1);
    s.f.battery.mv = 4190; s.f.battery.temp = 400; s.samples(1);     // another region, no hysteresis
    assert(s.is(Fcc, 2004000));
}

static void smallerLimitWins() {
    WiredSim warm(7, 250, 3700), cold(7, -50, 3700);
    for (WiredSim *s : {&warm, &cold}) { s->f.battery.qualified = false; s->samples(1); assert(s->is(Fv, 11700)); }
    assert(warm.is(Fcc, 700000) && cold.is(Fcc, 313000));
}

// The firmware's own limit is its maximum: what it reads back would be refused.
static void unplugged() {
    WiredSim s(7, 250, 4000);
    s.unplug();
    assert(!s.refused && s.is(Fcc, 6000000) && s.is(Fv, 13215) && s.is(ChgEn, 1));
    s.samples(3);
    assert(!s.m.fccTouched && !s.refused);
}

static void outsideTemperatures() {
    for (int temp : {-101, 530}) {
        WiredSim s(7, temp, 4000);
        assert(s.is(ChgEn, 0));
        s.f.battery.temp = 250; s.samples(1);
        assert(s.is(ChgEn, 1) && s.is(Fcc, 2003000));
    }
}

// A cell's voltage, the current of the series and the charge of all cells.
static void reported() {
    PbmState b = {};
    b.value[PbmVoltage] = 4000000; b.value[PbmCurrent] = -1000000;
    b.value[PbmFull] = b.value[PbmDesign] = 5000000; b.value[PbmChargeCounter] = 2500000; b.value[PbmCapacity] = 5000;
    const PowerValues p = mapPower(b, {}, {}, 0);
    assert(p.valid && p.amperageMa == 3000 && p.batteryPowerMw == 12000);
}

int main() {
    limitByCharger(); limitByVoltage(); smallerLimitWins(); unplugged(); outsideTemperatures(); reported();
}
