// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "../Sm8750Dpu/Sm8750DpuFlipClient.h"

namespace gopshot {

enum class BusyReason : unsigned { oddEpoch, initialLock, finalLock, scanoutChanged, finalEpoch, dpuBusy, count };

inline BusyReason dpuBusyReason(Sm8750DpuScanoutBusy busy)
{
    switch (busy) {
    case Sm8750DpuScanoutBusy::initialLock: return BusyReason::initialLock;
    case Sm8750DpuScanoutBusy::finalLock: return BusyReason::finalLock;
    case Sm8750DpuScanoutBusy::changed: return BusyReason::scanoutChanged;
    case Sm8750DpuScanoutBusy::none: return BusyReason::dpuBusy;
    }
    return BusyReason::dpuBusy;
}

inline const char *busyReasonName(BusyReason reason)
{
    static constexpr const char *names[] = {
        "odd-epoch", "initial-flip-lock", "final-flip-lock", "scanout-changed", "final-epoch", "dpu-busy"
    };
    static_assert(sizeof names / sizeof names[0] == unsigned(BusyReason::count));
    return names[unsigned(reason)];
}

struct BusyCounts {
    uint64_t byReason[unsigned(BusyReason::count)] = {};

    uint64_t record(BusyReason reason)
    {
        return __atomic_add_fetch(&byReason[unsigned(reason)], 1, __ATOMIC_RELAXED);
    }
};

}  // namespace gopshot
