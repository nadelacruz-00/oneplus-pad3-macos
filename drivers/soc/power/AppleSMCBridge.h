// SPDX-License-Identifier: BSD-2-Clause-Patent
// The AppleSMC endpoint that connects macOS powerd's charge limit (CHLS) to
// ErhaiPower's shared charge-limit setter.
#pragma once
#include <stdint.h>

class IOService;

extern "C" {
uint64_t erhai_power_charge_state(void);
bool erhai_power_set_smc_charge_limit(unsigned percent, uint8_t flags);
bool erhai_smc_start(IOService *owner);
}
