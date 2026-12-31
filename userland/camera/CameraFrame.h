// SPDX-License-Identifier: BSD-2-Clause-Patent
// Pure-C frame validation and BGRA conversion, for the clients and the host tests.
#pragma once

#include "ErhaiCameraIsp.h"
#include "Sm8750CameraABI.h"

#include <stddef.h>
#include <stdint.h>

// `rawAvail`: what is left of the ring from the frame's slot on.
static inline int erhaiCameraFrameValid(const Sm8750CameraLiveFrame *f, size_t rawAvail)
{
  return f && f->version == kSm8750CameraLiveVersion && f->slot < kSm8750CameraSlots && f->bytes <= kSm8750CameraSlotBytes &&
         erhaiIspOptics(f->sensor) && erhaiIspFrameValid(f, rawAvail);
}

// Half the resolution of a valid frame: 816x612 or 1052x780 on the tablet's long side.
static inline void erhaiCameraDefaultSize(const Sm8750CameraLiveFrame *f, uint32_t *dstW, uint32_t *dstH)
{
  erhaiIspUprightSize(f, dstW, dstH);
  *dstW = (*dstW / 2u) & ~1u;
  *dstH = (*dstH / 2u) & ~1u;
}

// A live frame as 32BGRA, through the pipeline and with the parameters ErhaiCameraExtension uses.
static inline int erhaiCameraRenderBgra(const Sm8750CameraLiveFrame *f,
                                        const uint8_t *raw, size_t rawAvail,
                                        uint16_t *lin, size_t linCap,
                                        ErhaiIspAwbState *awb,
                                        uint8_t *bgra, size_t bgraStride,
                                        uint32_t dstW, uint32_t dstH)
{
  if (!erhaiCameraFrameValid(f, rawAvail)) return -1;
  return erhaiIspRender(f, raw, rawAvail, lin, linCap, awb, NULL, 0 /* BGRA */, bgra, bgraStride, NULL, 0, dstW, dstH);
}
