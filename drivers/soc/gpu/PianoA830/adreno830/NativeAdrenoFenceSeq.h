/* SPDX-License-Identifier: MIT */
#ifndef NATIVE_ADRENO_FENCE_SEQ_H
#define NATIVE_ADRENO_FENCE_SEQ_H

#include <stdint.h>

/* Fence zero is reserved by ABI v2. Relative ordering uses the raw 32-bit
 * counter within a half range. Walks and counts omit the hole at rollover. */
constexpr uint32_t NativeAdrenoNextFence(uint32_t fence)
{
    return fence==UINT32_MAX?1u:fence+1;
}
constexpr uint32_t NativeAdrenoFenceDistance(uint32_t from,uint32_t to)
{
    return to-from-uint32_t(to<from);
}
constexpr uint32_t NativeAdrenoFenceBack(uint32_t fence,uint32_t steps)
{
    return fence-steps-uint32_t(fence<=steps);
}

#endif
