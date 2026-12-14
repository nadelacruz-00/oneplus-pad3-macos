// SPDX-License-Identifier: GPL-2.0-only
// Origin: yzddmr6/linux-sm8750@923afcd8b90b809a1a2925408b03434fe92df3ce
//   drivers/power/supply/sc8547a.c (Copyright (C) 2020-2023 Oplus): SC8547A registers, device id, ADC scales.
//   drivers/usb/typec/mux/wcd939x-usbss.c (Copyright (c) 2022 Qualcomm Innovation Center, Inc.;
//   Copyright (C) 2023 Linaro Ltd.): the USB subsystem's page selector and D+/D- switch registers.
// Origin: OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8750@e88857998f11f13eab8d2e09b944ddab2ec8007a
//   vendor/oplus/kernel/charger/v2/voocphy/phy/oplus_sc8547.h (Copyright (C) 2022-2023 Oplus): the die
//   temperature ADC (REG_1F/REG_20, 0.5 C) and the ADC high-byte masks, which the Linux port does not use.
#pragma once
#include <stdint.h>

namespace erhaipump::sc8547a {
constexpr uint8_t kChgCtrl = 0x07;       // CHG_EN bit 7, REG_RESET bit 6
constexpr uint8_t kModeWatchdog = 0x09;  // charge mode bit 7, watchdog bits 2:0
constexpr uint8_t kAdcCtrl = 0x11;       // ADC_EN bit 7, ADC_RATE bit 6 (1: one shot), freeze bit 5, done status bit 2
constexpr uint8_t kAdcEnable = 0x80;
constexpr uint8_t kDeviceIdReg = 0x36;
constexpr uint8_t kDeviceId = 0x67;
// Two-byte ADC results, high byte first: register, high-byte mask, scale numerator and denominator.
struct Adc { uint8_t reg, highMask; uint32_t num, den; };
constexpr Adc kIbus = {0x13, 0x0f, 1875, 1000};   // mA
constexpr Adc kVbus = {0x15, 0x0f, 375, 100};     // mV
constexpr Adc kVbat = {0x1b, 0x0f, 125, 100};     // mV
constexpr Adc kTdie = {0x1f, 0x01, 5, 1};         // tenths of a degree C (0.5 C a step)
// The rest of the Linux register map, used by the SUPERVOOC session.
constexpr uint8_t kVbatOvp = 0x00;          // 3.5 V + 25 mV a step, bit 5 set
constexpr uint8_t kBatOcp = 0x01;
constexpr uint8_t kVacOvp = 0x02;
constexpr uint8_t kVbusOvp = 0x04;
constexpr uint8_t kIbusOcpUcp = 0x05;       // IBUS_OCP 3:0 (1.2 A + 300 mA a step), UCP timing 5:4, UCP disable bit 7
constexpr uint8_t kConverterStatus = 0x06;  // switching bit 2
constexpr uint8_t kSoftStart = 0x08;        // SS_TIMEOUT bits 7:5 (0 disabled, 7: 81920 ms)
constexpr uint8_t kReg0d = 0x0d;
constexpr uint8_t kFlags = 0x0f;            // interrupt flags, read to clear; OVP/OCP bits 7:3
constexpr uint8_t kInsertMask = 0x10;
constexpr uint8_t kVsys = 0x19;             // two bytes, high first, 1.25 mV
constexpr uint8_t kDpdmCtrl = 0x21;
constexpr uint8_t kReg22 = 0x22;
constexpr uint8_t kVoocCtrl = 0x2b;
constexpr uint8_t kTxBuffer = 0x2c;         // word, 0x2d the high byte
constexpr uint8_t kTxBufferHigh = 0x2d;
constexpr uint8_t kRxBuffer = 0x2e;         // word: 0x2e the adapter's frame, 0x2f its RX/TX status
constexpr uint8_t kVoocIrqMask = 0x30;
constexpr uint8_t kPredata = 0x31;          // word
constexpr uint8_t kLooseDetect = 0x33;
constexpr uint8_t kReg3a = 0x3a;
constexpr uint8_t kOtgEn = 0x3b;
constexpr uint8_t kSecondaryVoocCtrl = 0x3c;
constexpr uint8_t kChgEn = 0x80, kRegReset = 0x40;   // in kChgCtrl; bit 0 marks the secondary
constexpr uint8_t kSwitching = 0x04;                 // in kConverterStatus (CP_SWITCHING_STAT)
constexpr uint8_t kWatchdogMask = 0x07;              // in kModeWatchdog
constexpr uint8_t kSvoocWatchdog = 0x13;             // 2:1, IBUS_UCP_RISE masked (bit 4), watchdog 1 s
}  // namespace erhaipump::sc8547a

namespace erhaipump::usbss {
// regmap range: page selector at 0x00, 0x100-byte window; register 0x4NN is page 4, offset NN.
constexpr uint8_t kPageSelect = 0x00;
constexpr uint16_t kSwitchEnable = 0x403;   // device enable bit 7, DNL bit 4, DPR bit 3
constexpr uint16_t kSwitchSelect0 = 0x404;  // DNL bits 5:4, DPR bits 3:2 (1: DN/DP, the SoC; 2: DN2/DR2, the charge pump)
constexpr uint16_t kSwitchSelect1 = 0x405;
constexpr uint16_t kFunctionEnable = 0x413;
constexpr uint16_t kUsbSsCntl = 0x419;      // RCO_EN bit 3, standby bit 4, mode bits 2:0 (5: USB)
constexpr uint16_t kRead[] = {kSwitchEnable, kSwitchSelect0, kSwitchSelect1, kFunctionEnable, kUsbSsCntl};
}  // namespace erhaipump::usbss
