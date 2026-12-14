// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "A830Votes.h"

// The GPU's highest available frequency (machdep.sm8750_gpu_max_available_mhz): S0 publishes the selected table's top once its
// inputs have passed validation; S10 replaces it with the DCVS ceiling in effect (lower when ACD did not come up).
class Adreno830OppMax {
    uint32_t mhz_ = 0;
public:
    void publish(const A830VoteTables &votes)
    {
        __atomic_store_n(&mhz_, votes.level[votes.levels - 1].khz / 1000, __ATOMIC_RELEASE);
    }
    void publishKhz(uint32_t khz) { __atomic_store_n(&mhz_, khz / 1000, __ATOMIC_RELEASE); }

    uint32_t mhz() const { return __atomic_load_n(&mhz_, __ATOMIC_ACQUIRE); }
};
