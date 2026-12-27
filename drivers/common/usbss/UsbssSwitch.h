// SPDX-License-Identifier: GPL-2.0-only
// WCD939x-USBSS switch sequence adapted from drivers/usb/typec/mux/wcd939x-usbss.c
// in yzddmr6/linux-sm8750@91cf63eb6f80c6dec942f7bdc95cb6b031677387.
// Copyright (c) 2022 Qualcomm Innovation Center, Inc. All rights reserved.
// Copyright (C) 2023 Linaro Ltd.
#pragma once
#include <stdint.h>

namespace sm8750usbss {

// regmap range: page selector at 0x00, 0x100-byte window; register 0x4NN is page 4, offset NN.
constexpr uint8_t kPageSelect = 0x00;
constexpr uint16_t kSwitchEnable = 0x403;   // device enable bit 7, DNL bit 4, DPR bit 3
constexpr uint16_t kSwitchSelect0 = 0x404;  // DNL bits 5:4, DPR bits 3:2 (1: DN/DP, the SoC; 2: DN2/DR2, the charge pump)
constexpr uint16_t kSwitchSelect1 = 0x405;
constexpr uint16_t kUsbSsCntl = 0x419;      // RCO_EN bit 3, standby bit 4, mode bits 2:0 (5: USB)
constexpr uint8_t kSwitchDeviceEnable = 0x80;
constexpr uint8_t kSwitchDpdmMask = 0x18;      // DNL bit 4, DPR bit 3
constexpr uint8_t kSwitchDpdmOn = 0x98;        // device enable | DNL | DPR
constexpr uint8_t kSwitchDpAux = 0x60;         // DP_AUXP/AUXM to SBU bits 6:5
constexpr uint8_t kSelectSoc = 0x14;           // DNL=1, DPR=1 (SoC)
constexpr uint8_t kSelectPump = 0x28;          // DNL=2, DPR=2 (charge pump)
constexpr uint8_t kSelectDpdmMask = 0x3c;      // DNL bits 5:4, DPR bits 3:2
constexpr uint8_t kSelectSbuNormal = 0x40;     // SBU1/SBU2 normal orientation
constexpr uint8_t kSelectSbuReverse = 0x80;    // SBU1/SBU2 flipped orientation
constexpr uint8_t kSelectSbuMask = 0xc0;
constexpr uint8_t kUsbSsUsbModeFull = 0x0d;    // RCO_EN | USB mode, never standby

constexpr uint16_t kRegSbu1 = 0x25;
constexpr uint16_t kRegSbu2 = 0x29;
constexpr uint16_t kRegDpCtrl0 = 0x80;
constexpr uint16_t kRegDpCtrl1 = 0x81;

constexpr int kErrNoDev = -19;

struct UsbssIo {
    void *ctx;
    int (*read)(void *ctx, uint16_t reg, uint8_t *value);
    int (*write)(void *ctx, uint16_t reg, uint8_t value);
};

inline bool isPumpRouted(uint8_t enable, uint8_t select0)
{
    return (enable & kSwitchDpdmMask) == kSwitchDpdmMask &&
           (select0 & kSelectDpdmMask) == kSelectPump;
}

inline int updateBits(const UsbssIo &io, uint16_t reg, uint8_t mask, uint8_t value)
{
    uint8_t cur = 0;
    const int ret = io.read(io.ctx, reg, &cur);
    if (ret) return ret;
    return io.write(io.ctx, reg, uint8_t((cur & ~mask) | (value & mask)));
}

// D+/D- to the charge pump or the SoC (wcd939x_usbss_dpdm_switch_fast_charge); the SBU pair keeps what it carries.
inline int routeDpdm(const UsbssIo &io, bool pump)
{
    uint8_t enable = 0, select = 0;
    int ret = io.read(io.ctx, kSwitchEnable, &enable);
    if (!ret) ret = io.read(io.ctx, kSwitchSelect0, &select);
    const uint8_t aux = enable & kSwitchDpAux, sbu = select & kSelectSbuMask;
    if (!ret) ret = io.write(io.ctx, kSwitchEnable, uint8_t(kSwitchDeviceEnable | aux));
    if (!ret) ret = io.write(io.ctx, kSwitchSelect0, uint8_t((pump ? kSelectPump : kSelectSoc) | sbu));
    if (!ret) ret = io.write(io.ctx, kSwitchEnable, uint8_t(kSwitchDpdmOn | aux));
    if (!ret) ret = io.write(io.ctx, kUsbSsCntl, kUsbSsUsbModeFull);
    return ret;
}

// DisplayPort's AUX on the SBU pair, or nothing; D+/D- keep what they carry (only the AUX switches open, change and
// close, as in OnePlus's wcd_usbss_display_port_switch_update; one write on the bus takes longer than they need to settle). Nothing is written when it is so already.
enum class Aux : uint8_t { off = 0, normal = kSelectSbuNormal, reverse = kSelectSbuReverse };
inline int routeAux(const UsbssIo &io, Aux aux)
{
    const uint8_t want = uint8_t(aux);
    uint8_t enable = 0, select = 0;
    int ret = io.read(io.ctx, kSwitchEnable, &enable);
    if (!ret) ret = io.read(io.ctx, kSwitchSelect0, &select);
    if (ret) return ret;
    if ((enable & kSwitchDpAux) == (want ? kSwitchDpAux : 0) && (select & kSelectSbuMask) == want) return 0;
    const uint8_t rest = uint8_t((enable & ~kSwitchDpAux) | kSwitchDeviceEnable);
    ret = io.write(io.ctx, kSwitchEnable, rest);
    if (want) {
        if (!ret) ret = updateBits(io, kSwitchSelect1, 0x01, 0);
        if (!ret) ret = updateBits(io, kRegSbu1, 0x08, 0x08);
        if (!ret) ret = updateBits(io, kRegSbu2, 0x08, 0x08);
        if (!ret) ret = updateBits(io, kRegDpCtrl1, 0x07, 0x05);
        if (!ret) ret = updateBits(io, kRegDpCtrl0, 0xe0, 0xe0);
    }
    if (!ret) ret = io.write(io.ctx, kSwitchSelect0, uint8_t((select & ~kSelectSbuMask) | want));
    if (!ret && want) ret = io.write(io.ctx, kSwitchEnable, uint8_t(rest | kSwitchDpAux));
    return ret;
}

}  // namespace sm8750usbss
