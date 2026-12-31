// SPDX-License-Identifier: GPL-2.0-only
// The amplifier's ready test, as sound/soc/codecs/aw88261.c checks SYSST before and after AMPPD is released
// (aw88261_dev_check_pll, aw88261_dev_check_sysst): the PLL locked and the clock stable. UVLS, BSTOCS, OCDS and
// OTHS report what the amplifier is already handling itself, and Linux does not count them.
#pragma once
#include "AwRegisters.h"

constexpr unsigned aw88261_ready = AW88261_BIT_PLL_CHECK;
