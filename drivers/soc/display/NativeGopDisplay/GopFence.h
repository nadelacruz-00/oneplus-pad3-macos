// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

namespace gopfence {

// Sm8750Gpu's blocking fence wait, woken by the GPU's fence interrupt: callPlatformFunction(kWaitFunction, false, fence,
// deadline (mach absolute time, 0 none), IOReturn *status). The status: Success (retired), NotResponding (the GPU is lost),
// Timeout (the deadline passed), NotReady (no GPU). The GPU's own hang detection, not the display, decides when a fence fails.
constexpr const char *kWaitFunction = "sm8750-gpu-fence-wait";
constexpr int32_t kSuccess = 0, kTimeout = int32_t(0xe00002d6), kNotReady = int32_t(0xe00002d8),
                  kNotResponding = int32_t(0xe00002ed);   // IOKit/IOReturn.h

enum class Outcome : uint8_t { Retired, Lost, Timeout, NotReady };

// call(fence, deadlineAbs, int32_t *status) returns the platform call's own result; one the GPU driver does not take is NotReady.
template <class Call> Outcome wait(uint32_t fence, uint64_t deadlineAbs, Call call)
{
    int32_t status = kNotReady;
    if (call(fence, deadlineAbs, &status) != kSuccess)
        return Outcome::NotReady;
    return status == kSuccess ? Outcome::Retired : status == kNotResponding ? Outcome::Lost
         : status == kTimeout ? Outcome::Timeout : Outcome::NotReady;
}

// Only a retired fence lets its frame be drawn; every other answer leaves the frame undrawn (the previous one stays).
constexpr bool drawable(Outcome o) { return o == Outcome::Retired; }
constexpr const char *name(Outcome o)
{
    return o == Outcome::Retired ? "retired" : o == Outcome::Lost ? "the GPU is lost" : o == Outcome::Timeout ? "timed out" : "no GPU";
}

} // namespace gopfence
