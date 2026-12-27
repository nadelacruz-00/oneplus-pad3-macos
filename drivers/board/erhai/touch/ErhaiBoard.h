// SPDX-License-Identifier: BSD-2-Clause-Patent
// sm8750-erhai.dts and drivers/input/touchscreen/nt36536 at linux-sm8750
// 658c139dd9f3f51acd019545febb65f7a7956be2. GPIO SPI uses the SE4 pins in mode 0.
#pragma once
#include <stdint.h>
#include "TouchBoard.h"
namespace erhai {
using sm8750touchboard::miso, sm8750touchboard::mosi, sm8750touchboard::clk, sm8750touchboard::cs, sm8750touchboard::irq,
    sm8750touchboard::spiMaxHz;
constexpr unsigned panelReset = 98;
constexpr int width = 2400, height = 3392;
}
