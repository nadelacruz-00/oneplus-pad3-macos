// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host tests for PowerSourceMap.h: AdapterDetails Description and PowerTelemetryData
// across every Supply::Path, PD contract, USB adapter type, and battery load case.
#include "PowerSourceMap.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
using namespace erhaipower;

static PbmState makeBattery(int32_t vbatUv, int32_t dischargeUa, bool online,
                            int32_t vbusUv = 0, int32_t ibusUa = 0, uint32_t adapterType = 0) {
    PbmState b = {};
    auto set = [&](int field, int32_t val) {
        b.value[field] = val;
        b.valid |= pagani_bm_bit(field);
    };
    set(PbmStatus, dischargeUa < 0 ? 1 : 2);
    set(PbmPresent, 1);
    set(PbmCapacity, 8200);
    set(PbmVoltage, vbatUv);
    set(PbmCurrent, dischargeUa);
    set(PbmTemperature, 3120);
    set(PbmChargeCounter, 9840000);
    set(PbmDesign, 12140000);
    set(PbmFull, 12000000);
    set(PbmUsbOnline, online ? 1 : 0);
    if (online) {
        set(PbmUsbVoltage, vbusUv);
        set(PbmUsbCurrent, ibusUa);
        set(PbmUsbAdapter, int32_t(adapterType));
        set(PbmUsbCurrentMax, 2000000);
        set(PbmUsbInputLimit, 1500000);
    }
    return b;
}

static Sm8750ChargeContract makeContract(uint64_t now, bool pd, uint8_t proto, uint32_t mv, uint32_t ma) {
    Sm8750ChargeContract c = {};
    c.status_valid = 1;
    c.connected = 1;
    c.sink = 1;
    c.pd = pd ? 1 : 0;
    c.valid = pd && mv > 0 && ma > 0 ? 1 : 0;
    c.protocol = proto;
    c.mv = mv;
    c.ma = ma;
    c.updated_ms = now;
    return c;
}

static void testOffline() {
    const uint64_t now = 10000;
    // Discharging at 1500 mA, pack 3900 mV -> BatteryPower = -5850 mW, SystemLoad = 5850 mW.
    PbmState b = makeBattery(3900000, 1500000, false);
    Sm8750ChargeContract c = {};
    ChargeView view;
    view.modelKnown = true;
    view.online = false;
    PowerValues p = mapPower(b, c, view, now);
    assert(p.valid);
    assert(!p.online);
    assert(p.description == nullptr);
    assert(p.systemVoltageInMv == 0 && p.systemCurrentInMa == 0 && p.systemPowerInMw == 0);
    assert(p.batteryPowerMw == -5850);
    assert(p.systemLoadMw == 5850);
    puts("offline: description absent, BatteryPower negative, SystemLoad equals discharge");
}

static void testSupervoocPump() {
    const uint64_t now = 10000;
    // Pack charging at 9190 mA, 4200 mV -> +38598 mW; pumps draw 10.9 V * 4.12 A = 44908 mW.
    // Buck VBUS/IBUS reads low/zero while pumps hold input; telemetry must take pump draw.
    PbmState b = makeBattery(4200000, -9190000, true, 5000000, 0, 2);
    Sm8750ChargeContract c = {};
    ChargeView view;
    view.modelKnown = true;
    view.online = true;
    view.pump = true;
    view.path = PathPump;
    view.svooc = true;
    view.pumpMv = 10900;
    view.pumpMa = 4120;
    view.pumpW = 100;
    PowerValues p = mapPower(b, c, view, now);
    assert(p.valid && p.online && p.charging);
    assert(p.description && strcmp(p.description, "SUPERVOOC") == 0);
    assert(p.watts == 100);
    assert(p.systemVoltageInMv == 10900);
    assert(p.systemCurrentInMa == 4120);
    assert(p.systemPowerInMw == 44908);
    assert(p.batteryPowerMw == 38598);
    assert(p.systemLoadMw == 44908 - 38598);
    puts("SUPERVOOC pump: description=SUPERVOOC, input from pumpMv*pumpMa, load=in-batt");
}

static void testPpsPump() {
    const uint64_t now = 10000;
    PbmState b = makeBattery(4100000, -7500000, true, 8800000, 100000, 17);
    Sm8750ChargeContract c = makeContract(now, true, SM8750_CONTRACT_PPS, 8800, 4000);
    ChargeView view;
    view.modelKnown = true;
    view.online = true;
    view.pump = true;
    view.path = PathPps;
    view.pumpMv = 8800;
    view.pumpMa = 4200;
    view.pumpW = 45;
    PowerValues p = mapPower(b, c, view, now);
    assert(p.valid && p.online);
    assert(p.description && strcmp(p.description, "PD PPS") == 0);
    assert(p.watts == 45);
    assert(p.systemVoltageInMv == 8800);
    assert(p.systemCurrentInMa == 4200);
    assert(p.systemPowerInMw == 36960);
    assert(p.batteryPowerMw == 30750);
    assert(p.systemLoadMw == 36960 - 30750);
    puts("PD PPS pump: description=PD PPS, input from pump draw");
}

static void testFixed9Pd() {
    const uint64_t now = 10000;
    // Raised 9 V PD: contract/rated is 9 V 3 A (27 W), live VBUS/IBUS is 8.95 V * 2.40 A = 21480 mW.
    PbmState b = makeBattery(4000000, -4000000, true, 8950000, 2400000, 17);
    Sm8750ChargeContract c = makeContract(now, true, SM8750_CONTRACT_FIXED, 9000, 3000);
    ChargeView view;
    view.modelKnown = true;
    view.online = true;
    view.raised = true;
    view.path = PathFixed9;
    view.mv = 9000;
    view.ma = 3000;
    PowerValues p = mapPower(b, c, view, now);
    assert(p.valid && p.online);
    assert(p.description && strcmp(p.description, "PD") == 0);
    assert(p.watts == 27);
    assert(p.systemVoltageInMv == 8950);
    assert(p.systemCurrentInMa == 2400);
    assert(p.systemPowerInMw == 21480);
    assert(p.batteryPowerMw == 16000);
    assert(p.systemLoadMw == 5480);
    puts("PD fixed 9 V: description=PD, input from live VBUS*IBUS");
}

static void testQc9() {
    const uint64_t now = 10000;
    PbmState b = makeBattery(4000000, -3200000, true, 9020000, 1950000, 0x81);
    Sm8750ChargeContract c = {};
    ChargeView view;
    view.modelKnown = true;
    view.online = true;
    view.raised = true;
    view.path = PathQc9;
    view.mv = 9000;
    view.ma = 2000;
    PowerValues p = mapPower(b, c, view, now);
    assert(p.valid && p.online);
    assert(p.description && strcmp(p.description, "QC") == 0);
    assert(p.systemVoltageInMv == 9020);
    assert(p.systemCurrentInMa == 1950);
    assert(p.systemPowerInMw == 17589);
    assert(p.batteryPowerMw == 12800);
    assert(p.systemLoadMw == 4789);
    puts("QC 9 V: description=QC, input from live VBUS*IBUS");
}

static void testBasePaths() {
    const uint64_t now = 10000;
    ChargeView view;
    view.modelKnown = true;
    view.online = true;
    view.path = PathBase;

    // 5 V PD fixed contract
    {
        PbmState b = makeBattery(4000000, -1500000, true, 5050000, 2000000, 17);
        Sm8750ChargeContract c = makeContract(now, true, SM8750_CONTRACT_FIXED, 5000, 3000);
        PowerValues p = mapPower(b, c, view, now);
        assert(p.description && strcmp(p.description, "PD") == 0);
        assert(p.systemPowerInMw == 10100);
    }
    // 5 V PD PPS contract
    {
        PbmState b = makeBattery(4000000, -1500000, true, 5000000, 2000000, 17);
        Sm8750ChargeContract c = makeContract(now, true, SM8750_CONTRACT_PPS, 5000, 3000);
        PowerValues p = mapPower(b, c, view, now);
        assert(p.description && strcmp(p.description, "PD PPS") == 0);
    }
    // SUPERVOOC buck tail: even if APSD reports SDP (1) or HVDCP (0x81), svooc evidence wins
    {
        ChargeView tail = view;
        tail.svooc = true;
        PbmState b = makeBattery(4350000, -1000000, true, 5000000, 1500000, 1);
        Sm8750ChargeContract c = {};
        PowerValues p = mapPower(b, c, tail, now);
        assert(p.description && strcmp(p.description, "SUPERVOOC") == 0);
        assert(p.systemVoltageInMv == 5000 && p.systemCurrentInMa == 1500 && p.systemPowerInMw == 7500);
    }
    // HVDCP at 5 V (base path)
    {
        PbmState b = makeBattery(4000000, -1200000, true, 5000000, 1500000, 0x80);
        Sm8750ChargeContract c = {};
        PowerValues p = mapPower(b, c, view, now);
        assert(p.description && strcmp(p.description, "QC") == 0);
    }
    // USB DCP (2) and Apple brick (9)
    const uint32_t dcps[] = {2u, 9u};
    for (uint32_t adap : dcps) {
        PbmState b = makeBattery(4000000, -1200000, true, 5000000, 1800000, adap);
        Sm8750ChargeContract c = {};
        PowerValues p = mapPower(b, c, view, now);
        assert(p.description && strcmp(p.description, "USB DCP") == 0);
        assert(p.systemPowerInMw == 9000);
    }
    // USB CDP (3)
    {
        PbmState b = makeBattery(4000000, -800000, true, 5000000, 1400000, 3);
        Sm8750ChargeContract c = {};
        PowerValues p = mapPower(b, c, view, now);
        assert(p.description && strcmp(p.description, "USB CDP") == 0);
    }
    // USB-C non-PD (5)
    {
        PbmState b = makeBattery(4000000, -1000000, true, 5000000, 1500000, 5);
        Sm8750ChargeContract c = {};
        PowerValues p = mapPower(b, c, view, now);
        assert(p.description && strcmp(p.description, "USB-C") == 0);
    }
    // Computer USB port (SDP = 1), weak source: input 2.5 W, battery discharging -4.0 W -> load 6.5 W
    {
        PbmState b = makeBattery(4000000, 1000000, true, 5000000, 500000, 1);
        Sm8750ChargeContract c = {};
        PowerValues p = mapPower(b, c, view, now);
        assert(p.description && strcmp(p.description, "USB") == 0);
        assert(p.systemPowerInMw == 2500);
        assert(p.batteryPowerMw == -4000);
        assert(p.systemLoadMw == 6500);
    }
    // Negative IBUS and transient BatteryPower > SystemPowerIn clamp safely to 0
    {
        PbmState b = makeBattery(4000000, -2000000, true, 5000000, -100000, 2);
        Sm8750ChargeContract c = {};
        PowerValues p = mapPower(b, c, view, now);
        assert(p.systemCurrentInMa == 0 && p.systemPowerInMw == 0);
        assert(p.batteryPowerMw == 8000);
        assert(p.systemLoadMw == 0);
    }
    puts("base paths: PD, PD PPS, SUPERVOOC tail, QC, USB DCP, USB CDP, USB-C, USB, weak port, clamping");
}

static void testCycleCount() {
    const uint64_t now = 10000;
    Sm8750ChargeContract c = {};
    ChargeView view;
    view.modelKnown = true;
    view.online = false;

    // PbmCycles not yet valid.
    {
        PbmState b = makeBattery(3900000, 1500000, false);
        PowerValues p = mapPower(b, c, view, now);
        assert(p.valid && !p.hasCycleCount && p.cycleCount == 0);
    }
    // PbmCycles valid and zero (new pack).
    {
        PbmState b = makeBattery(3900000, 1500000, false);
        b.value[PbmCycles] = 0;
        b.valid |= pagani_bm_bit(PbmCycles);
        PowerValues p = mapPower(b, c, view, now);
        assert(p.valid && p.hasCycleCount && p.cycleCount == 0);
    }
    // PbmCycles valid positive.
    {
        PbmState b = makeBattery(3900000, 1500000, false);
        b.value[PbmCycles] = 3;
        b.valid |= pagani_bm_bit(PbmCycles);
        PowerValues p = mapPower(b, c, view, now);
        assert(p.valid && p.hasCycleCount && p.cycleCount == 3);
    }
    // Negative sentinel rejected.
    {
        PbmState b = makeBattery(3900000, 1500000, false);
        b.value[PbmCycles] = -1;
        b.valid |= pagani_bm_bit(PbmCycles);
        PowerValues p = mapPower(b, c, view, now);
        assert(p.valid && !p.hasCycleCount && p.cycleCount == 0);
    }
    puts("cycle count mapping: absent, zero, positive, negative sentinel rejected");
}

static void testLimitHeld() {
    const uint64_t now = 10000;
    PbmState b = makeBattery(4000000, -1500000, true);
    b.value[PbmTimeToFull] = 3600;
    b.valid |= pagani_bm_bit(PbmTimeToFull);
    Sm8750ChargeContract c = {};
    ChargeView view;
    view.modelKnown = true;
    view.online = true;
    PowerValues p = mapPower(b, c, view, now);
    assert(p.valid && p.online && p.charging && !p.full && p.toFull == 60);
    assert(notChargingReason(p, view) == 0);

    view.limitHeld = true;
    p = mapPower(b, c, view, now);
    assert(p.valid && p.online && !p.charging && !p.full && p.toFull == 65535);
    assert(notChargingReason(p, view) == 0x01000000u);

    view.limitHeld = false;
    p = mapPower(b, c, view, now);
    assert(p.charging && notChargingReason(p, view) == 0);

    PbmState offline = makeBattery(4000000, 1500000, false);
    view.online = false;
    view.limitHeld = true;
    p = mapPower(offline, c, view, now);
    assert(!p.online && !p.charging && !p.full && notChargingReason(p, view) == 0);
    puts("limit hold: charging off, toFull=65535, NotChargingReason bit 24 only while online");
}

int main() {
    testOffline();
    testSupervoocPump();
    testPpsPump();
    testFixed9Pd();
    testQc9();
    testBasePaths();
    testCycleCount();
    testLimitHeld();
    return 0;
}
