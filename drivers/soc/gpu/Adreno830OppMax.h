// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "A830Votes.h"

// S0 publishes the selected table's top frequency once its inputs have passed validation.
class Adreno830OppMax {
    uint32_t mhz_ = 0;
public:
    void publish(const A830VoteTables &votes)
    {
        __atomic_store_n(&mhz_, votes.level[votes.levels - 1].khz / 1000, __ATOMIC_RELEASE);
    }

    uint32_t mhz() const { return __atomic_load_n(&mhz_, __ATOMIC_ACQUIRE); }
};
