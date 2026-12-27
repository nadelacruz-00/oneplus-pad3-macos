// SPDX-License-Identifier: BSD-2-Clause-Patent
#ifndef SM8750_GPU_IDLE_H
#define SM8750_GPU_IDLE_H

#include <stdint.h>

namespace sm8750gpu {

// pagani_screen_state after the display's state became OFF (true) or on: bit 0 the state, a change counted above it.
inline uint32_t screenWord(uint32_t before, bool off)
{
  if (((before & 1u) != 0) == off) return before;
  return ((((before >> 1) + 1u) << 1) & ~1u) | (off ? 1u : 0u);
}

}  // namespace sm8750gpu

#endif
