// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

namespace sm8750tlmm {
// The TLMM control word of a pin state: pull (-1 down, 0 none, 1 up), function, drive in mA (2..16), output enable.
inline uint32_t pinConfig(int pull, unsigned function, unsigned driveMa, bool output)
{
  const uint32_t pullBits = pull < 0 ? 1u : pull > 0 ? 3u : 0u;
  const uint32_t drive = driveMa >= 2 && driveMa <= 16 ? driveMa / 2 - 1 : 0u;
  return pullBits | (function & 0xfu) << 2 | (drive & 7u) << 6 | (output ? 1u << 9 : 0u);
}
}
