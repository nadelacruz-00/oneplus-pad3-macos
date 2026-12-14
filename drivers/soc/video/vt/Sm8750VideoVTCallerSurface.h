// SPDX-License-Identifier: BSD-2-Clause-Patent
// Copyright (c) 2026 OnePlus Pad 2 Pro macOS Port Contributors.
// A client's IOSurface as AppleAVD, AppleAVE2 and AppleVideoToolboxParavirtualization reach theirs:
// IOSurfaceRoot::lookupSurface with the task that opened the user client admits only what that task may see.
#pragma once
#include <IOKit/IOService.h>
#include <IOKit/IOMemoryDescriptor.h>
#include "Sm8750VideoVTContract.h"

namespace sm8750video {
namespace vtsurface {

// IOSurface.kext's exported members, called with the object first. A writing device unlock bumps the seed.
OSObject *rootLookupSurface(OSObject *root, uint32_t id, task_t task)
  __asm("__ZN13IOSurfaceRoot13lookupSurfaceEjP4task");
IOMemoryDescriptor *surfaceMemory(const OSObject *surface) __asm("__ZNK9IOSurface19getMemoryDescriptorEv");
uint64_t surfaceAllocOffset(const OSObject *surface) __asm("__ZNK9IOSurface14getAllocOffsetEv");
uint64_t surfaceAllocSize(const OSObject *surface) __asm("__ZNK9IOSurface12getAllocSizeEv");
uint32_t surfacePixelFormat(const OSObject *surface) __asm("__ZNK9IOSurface14getPixelFormatEv");
uint32_t surfacePlaneCount(const OSObject *surface) __asm("__ZNK9IOSurface13getPlaneCountEv");
uint64_t surfacePlaneWidth(const OSObject *surface, uint32_t plane) __asm("__ZNK9IOSurface13getPlaneWidthEj");
uint64_t surfacePlaneHeight(const OSObject *surface, uint32_t plane) __asm("__ZNK9IOSurface14getPlaneHeightEj");
uint64_t surfacePlaneOffset(const OSObject *surface, uint32_t plane) __asm("__ZNK9IOSurface14getPlaneOffsetEj");
uint64_t surfacePlaneBytesPerRow(const OSObject *surface, uint32_t plane)
  __asm("__ZNK9IOSurface19getPlaneBytesPerRowEj");
uint8_t surfacePlaneCompression(const OSObject *surface, uint32_t plane)
  __asm("__ZNK9IOSurface25getCompressionTypeOfPlaneEj");
IOReturn deviceLockSurface(OSObject *surface, uint32_t options) __asm("__ZN9IOSurface17deviceLockSurfaceEj");
IOReturn deviceUnlockSurface(OSObject *surface, uint32_t options) __asm("__ZN9IOSurface19deviceUnlockSurfaceEj");

constexpr uint32_t kLockWrite = 0;
constexpr uint32_t kLockReadOnly = 1;  // kIOSurfaceLockReadOnly, IOSurfaceTypes.h

// Held from resolve() to release(); layout's plane offsets count from `offset` in the surface's own memory.
struct Caller {
  OSObject *surface = nullptr;
  IOMemoryDescriptor *memory = nullptr;
  uint64_t offset = 0;
  vtcontract::Surface layout;
  uint32_t lockOptions = 0;
  bool locked = false;
};

inline void lock(Caller &c, uint32_t options)
{
  if (!c.surface || c.locked) return;
  deviceLockSurface(c.surface, options);
  c.lockOptions = options;
  c.locked = true;
}

inline void unlock(Caller &c)
{
  if (!c.locked) return;
  deviceUnlockSurface(c.surface, c.lockOptions);
  c.locked = false;
}

inline void release(Caller &c)
{
  unlock(c);
  OSSafeReleaseNULL(c.surface);
  c = Caller();
}

// False with nothing held when IOSurface refuses the task or the allocation lies outside its memory.
inline bool resolve(task_t task, uint32_t id, Caller &c)
{
  c = Caller();
  if (!task || !id) return false;
  OSDictionary *matching = IOService::nameMatching("IOSurfaceRoot");
  IOService *root = matching ? IOService::copyMatchingService(matching) : nullptr;
  OSSafeReleaseNULL(matching);
  OSObject *surface = root && root->metaCast("IOSurfaceRoot") ? rootLookupSurface(root, id, task) : nullptr;
  OSSafeReleaseNULL(root);
  if (!surface) return false;
  c.surface = surface;
  c.memory = surfaceMemory(surface);
  c.offset = surfaceAllocOffset(surface);
  vtcontract::Surface &v = c.layout;
  v.id = id;
  v.size = surfaceAllocSize(surface);
  v.format = surfacePixelFormat(surface);
  v.planes = surfacePlaneCount(surface);
  for (uint32_t p = 0; p < 2 && p < v.planes; ++p)
    v.plane[p] = {surfacePlaneWidth(surface, p), surfacePlaneHeight(surface, p), surfacePlaneOffset(surface, p),
                  surfacePlaneBytesPerRow(surface, p), surfacePlaneCompression(surface, p)};
  if (c.memory && c.offset <= c.memory->getLength() && v.size <= c.memory->getLength() - c.offset) return true;
  release(c);
  return false;
}

} // namespace vtsurface
} // namespace sm8750video
