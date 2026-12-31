// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <pexpert/pexpert.h>
#include <stdint.h>

// A number in the boot arguments, the fallback without one.
static inline uint32_t bootArg(const char *name, uint32_t fallback = 0)
{
  uint32_t v = fallback;
  return PE_parse_boot_argn(name, &v, sizeof v) ? v : fallback;
}
