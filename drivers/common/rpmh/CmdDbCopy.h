// SPDX-License-Identifier: BSD-2-Clause-Patent
// The kernel's way to AOP's command database (CmdDb.h).
#pragma once
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>
#include "CmdDb.h"

// A copy for the lookups, null when there is none. The database is no-map memory: aligned words through an uncached map.
inline uint8_t *sm8750CmdDbCopy()
{
  IODeviceMemory *memory = IODeviceMemory::withRange(SM8750_CMD_DB_PHYS, Sm8750CmdDbBytes);
  IOMemoryMap *map = memory ? memory->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
  OSSafeReleaseNULL(memory);
  uint32_t *copy = map ? static_cast<uint32_t *>(IOMallocData(Sm8750CmdDbBytes)) : nullptr;
  if (copy) {
    const auto *words = reinterpret_cast<const volatile uint32_t *>(map->getVirtualAddress());
    for (uint32_t i = 0; i < Sm8750CmdDbBytes / 4; ++i) copy[i] = words[i];
  }
  OSSafeReleaseNULL(map);
  return reinterpret_cast<uint8_t *>(copy);
}
inline void sm8750CmdDbFree(uint8_t *copy)
{
  if (copy) IOFreeData(copy, Sm8750CmdDbBytes);
}
