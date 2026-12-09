// SPDX-License-Identifier: GPL-2.0-only
// Register planning adapted from drivers/usb/typec/mux/wcd939x-usbss.c,
// https://github.com/yzddmr6/linux-sm8750, commit 91cf63eb6f80c6dec942f7bdc95cb6b031677387.
// Copyright (c) 2022 Qualcomm Innovation Center, Inc. All rights reserved.
// Copyright (C) 2023 Linaro Ltd.
#pragma once
#include <stdint.h>
namespace sm8750dp {
struct WcdRegister { uint16_t address; uint8_t mask, value; };
struct WcdPlan { WcdRegister registers[16]; unsigned count; bool valid; };
inline WcdPlan wcdPlan(bool dp, bool usb, unsigned orientation) {
    WcdPlan p = {};
    if (orientation > 1) return p;
    p.valid = true;
    p.registers[p.count++] = {0x403, 0xff, 0x80};
    p.registers[p.count++] = {0x404, 0xff, 0};
    p.registers[p.count++] = {0x405, 0x01, 0};
    p.registers[p.count++] = {0x25, 0x08, 0x08};
    p.registers[p.count++] = {0x29, 0x08, 0x08};
    p.registers[p.count++] = {0x415, 0x80, 0};
    // FSM trigger and the hardware's 35us off / 15us on settling times
    // belong to a future write adapter, not to this read-only final-state plan.
    p.registers[p.count++] = {0x419, 0x07, 0x05};
    if (usb) p.registers[p.count++] = {0x415, 0x80, 0x80};
    if (dp) {
        p.registers[p.count++] = {0x81, 0x07, 5};
        p.registers[p.count++] = {0x80, 0xe0, 0xe0};
    }
    p.registers[p.count++] = {0x404, 0xff, uint8_t((usb ? 0x14 : 0) | (dp ? orientation ? 0x80 : 0x40 : 0))};
    p.registers[p.count++] = {0x403, 0xff, uint8_t(0x80 | (usb ? 0x18 : 0) | (dp ? 0x60 : 0))};
    return p;
}
// Read callback accepts logical paged register addresses. No device writes here.
// Only compare the final state of a register, never the intermediate disable.
template<class Read> bool wcdMatches(const WcdPlan &p, Read read) {
    if (!p.valid) return false;
    for (unsigned i = 0; i < p.count; ++i) {
        bool superseded = false;
        for (unsigned j = i + 1; j < p.count; ++j) if (p.registers[j].address == p.registers[i].address) superseded = true;
        if (superseded) continue;
        uint8_t value;
        if (!read(p.registers[i].address, value) || (value & p.registers[i].mask) != p.registers[i].value) return false;
    }
    return true;
}
}
