// SPDX-License-Identifier: GPL-2.0-only
// Hardware reference: yzddmr6/linux-sm8750 at 658c139dd9f3f51acd019545febb65f7a7956be2,
// drivers/media/i2c/sc1300cs.c and sc820cs.c. Register tables retain their provenance.
// Gain encoding reference: Copyright (C) 2015, 2018 MediaTek Inc.
// Origin: https://github.com/oppo-source/android_kernel_oppo_mt6835
// commit 9c93b939b3198a82775bbe3fb74f6e647b533825 (GPL-2.0).
#pragma once
#include "SensorChip.h"
#include "Sm8750CameraABI.h"
#include "SmartSensTables.h"
namespace erhaicamera {
template<size_t N, size_t M>
bool smartSensConfigure(const RegisterBus &bus, const Register (&full)[N], const Register (&binning)[M], unsigned columns, unsigned lines) {
    if (!bus.write(0x0103, 1, 1)) return false;
    bus.delay(11000);   // software reset, as in the Linux drivers
    return bus.table(full) && bus.table(binning) && bus.write(0x320c, 2, columns) && bus.write(0x320e, 2, lines) &&
           bus.write(0x3221, 1, 0);   // no mirror, no flip
}
inline bool smartSensControls(const RegisterBus &bus, unsigned coarseRegister, unsigned exposure, unsigned gain) {
    unsigned stage = 0;
    while (stage < 4 && gain >= (2048u << stage)) ++stage;
    constexpr unsigned coarse[] = {0, 8, 9, 11, 15};
    return bus.write(0x3e00, 3, exposure << 5) && bus.write(coarseRegister, 1, coarse[stage]) &&
           bus.write(0x3e07, 1, (gain >> stage) >> 3);
}
// Both read out BGGR in these modes (0x3221 = 0, even window start). The Linux reference drivers declare RGGB from Android bus
// captures without a colour target, which swaps red and blue in the software ISP.
constexpr SensorChip SC1300CS = {
    .name = "SC1300CS", .idRegister = 0x3107, .id = 0xc658, .mclkHz = 24000000,
    .powerOn = {{Supply::dovdd, 1500}, {Supply::dvdd, 1500}, {Supply::avdd, 1500}},
    .width = 2104, .height = 1560, .lines = 3200, .linkHz = 600000000, .bayer = kSm8750CameraBGGR,
    .exposure = {.minimum = 4, .margin = 5, .step = 2}, .gainMax = 16384,
    .configure = [](const RegisterBus &bus) { return smartSensConfigure(bus, sc1300cs_mode, sc1300cs_binning, 1250, 3200); },
    .controls = [](const RegisterBus &bus, unsigned e, unsigned g) { return smartSensControls(bus, 0x3e09, e, g); },
};
constexpr SensorChip SC820CS = {
    .name = "SC820CS", .idRegister = 0x3107, .id = 0xd154, .mclkHz = 24000000,
    .powerOn = {{Supply::dovdd, 1500}, {Supply::dvdd, 1500}, {Supply::avdd, 1500}},
    .width = 1632, .height = 1224, .lines = 2500, .linkHz = 368000000, .bayer = kSm8750CameraBGGR,
    .exposure = {.minimum = 2, .margin = 4, .step = 1}, .gainMax = 16384,
    .configure = [](const RegisterBus &bus) { return smartSensConfigure(bus, sc820cs_mode, sc820cs_binning, 1760, 2500); },
    .controls = [](const RegisterBus &bus, unsigned e, unsigned g) { return smartSensControls(bus, 0x3e08, e, g); },
};
}
