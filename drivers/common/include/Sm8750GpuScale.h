// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <SurfacePixels.h>
class IOBufferMemoryDescriptor;

// The GPU draws a frame at the size of the display's mode, for the pipes that have no scaler (DMA0 and 1, the external display's), and one
// of a format the pipes do not read at any size.
// Sm8750Gpu's service answers callPlatformFunction(kGpuScaleFunction, false, GpuScale *) with kIOReturnSuccess once the picture is in the
// target; the frame itself needs no wait, as the GPU takes the two in order. kIOReturnBadArgument: such a frame it cannot draw. With any
// other answer there is no picture yet.
// A null request: nothing is scaled any more, and what is kept for it goes. One thread at a time.
constexpr const char *kGpuScaleFunction = "sm8750-gpu-scale";

struct GpuScale {
  struct Box {
    int32_t x, y, w, h;
    bool in(uint32_t width, uint32_t height) const
    {
      return x >= 0 && y >= 0 && w > 0 && h > 0 && uint32_t(w) <= width && uint32_t(h) <= height && uint32_t(x) <= width - uint32_t(w) &&
             uint32_t(y) <= height - uint32_t(h);
    }
  };
  const void *surface;                 // the IOSurface, which the caller holds
  SurfacePixels pixels;
  uint32_t width, height;
  Box source;                          // what is shown of it; may reach a column past an odd width, which is the last one again
  IOBufferMemoryDescriptor *target;    // of the kernel's, gpuScaleBytes() long; held until two others were used, or the null request
  uint32_t targetWidth, targetHeight;
  Box destination;                     // black around it
  uint64_t wanted, period;             // as in GpuFrame
  uint32_t format;                     // of plain rows: 'BGRA', 'l10r', 'w30r', 'w40a', 'L565' or 'RGhA'
};

// The picture lies in the target as the compositor's own frames do: compressed, ten bits a colour. Of 'w30r' and 'w40a' it has the codes of
// 'w30r', of the others 0 to 1023 for 0 to 1.
constexpr SurfacePixels gpuScalePixels(uint32_t width, uint32_t height)
{
  return surfacePixels({0, width, height, 0, 4, 1, SurfaceCompressionAgx, 1, UINT64_MAX});
}
// What a surface's pixels take of it from its start on: tiles are 16 rows high.
constexpr uint64_t gpuScaleBytes(const SurfacePixels &p, uint32_t height)
{
  return p.offset + (p.flagsBytes ? surfaceAlign(p.bytesPerRow * surfaceAlign(height, 16), 4096) : p.bytesPerRow * height);
}
