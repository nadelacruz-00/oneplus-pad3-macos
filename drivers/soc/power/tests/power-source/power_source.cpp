// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host test for PowerSource.cpp property publication and stale reset.
#include "../../PowerSource.cpp"
#include <assert.h>
#include <stdio.h>

using namespace erhaipower;

static PbmState makeBattery(int32_t vbatUv, int32_t currentUa, bool online) {
    PbmState b = {};
    auto set = [&](int field, int32_t val) {
        b.value[field] = val;
        b.valid |= pagani_bm_bit(field);
    };
    set(PbmStatus, currentUa < 0 ? 1 : 2);
    set(PbmPresent, 1);
    set(PbmCapacity, 8200);
    set(PbmVoltage, vbatUv);
    set(PbmCurrent, currentUa);
    set(PbmTemperature, 3120);
    set(PbmChargeCounter, 9840000);
    set(PbmDesign, 12140000);
    set(PbmFull, 12000000);
    set(PbmUsbOnline, online ? 1 : 0);
    set(PbmUsbVoltage, 5000000);
    set(PbmUsbCurrent, 1500000);
    set(PbmUsbAdapter, 17);
    set(PbmUsbCurrentMax, 2000000);
    set(PbmUsbInputLimit, 1500000);
    return b;
}

static const OSNumber *chargerReason() {
    auto *data = dynamic_cast<const OSDictionary *>(erhaipower::published->psProperty("ChargerData"));
    return data ? dynamic_cast<const OSNumber *>(data->getObject("NotChargingReason")) : nullptr;
}

static void checkReason(uint64_t expected) {
    const OSNumber *nested = chargerReason();
    assert(nested && nested->bits() == 64 && nested->value() == expected);
}

int main() {
    IOService owner;
    Sm8750ChargeContract contract = {};
    ChargeView view;
    view.modelKnown = true;
    view.online = true;
    view.enabled = true;
    view.limitHeld = true;
    PbmState battery = makeBattery(4000000, -1500000, true);

    assert(publish(&owner, battery, contract, view, 10000));
    assert(published && published->isCharging() == false);
    const OSBoolean *full = dynamic_cast<const OSBoolean *>(published->psProperty("FullyCharged"));
    assert(full && full->getValue() == false);
    checkReason(0x01000000u);

    view.limitHeld = false;
    assert(publish(&owner, battery, contract, view, 10000));
    assert(published->isCharging() == true);
    checkReason(0);

    view.limitHeld = true;
    assert(publish(&owner, battery, contract, view, 10000));
    checkReason(0x01000000u);
    invalidate();
    const OSBoolean *valid = dynamic_cast<const OSBoolean *>(published->psProperty("TelemetryValid"));
    assert(valid && valid->getValue() == false);
    checkReason(0);

    PbmState offline = makeBattery(4000000, 1500000, false);
    view.online = false;
    view.limitHeld = true;
    assert(publish(&owner, offline, contract, view, 10000));
    assert(published->isCharging() == false);
    checkReason(0);

    puts("PowerSource: ChargerData NotChargingReason is 64-bit and resets on release/stale");
    return 0;
}
