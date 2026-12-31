// SPDX-License-Identifier: BSD-2-Clause-Patent
// A test frame through the picture pipeline: with one matrix and no lens shading, or as the given camera's.
#pragma once
#include "ErhaiCameraIsp.h"

static inline Sm8750CameraLiveFrame testFrame(uint32_t sensor, size_t rawBytes, uint32_t w, uint32_t h, uint32_t stride,
                                              uint32_t bayer, uint32_t turn, float gain, uint32_t exposure)
{
  Sm8750CameraLiveFrame f;
  memset(&f, 0, sizeof f);
  f.version = kSm8750CameraLiveVersion;
  f.sensor = sensor;
  f.width = w;
  f.height = h;
  f.stride = stride;
  f.bayer = bayer;
  f.black = 64u;
  f.exposure = exposure;
  f.gain = (uint32_t)(gain * 1024.0f);
  f.gainUnit = 1024u;
  f.bytes = (uint32_t)rawBytes;
  f.turn = turn;
  f.lineNs = sensor == kSm8750CameraFront ? 13333u : 10416u;
  return f;
}

// As the rear or the front camera of a tablet lying on its long side.
static inline int renderAs(uint32_t sensor, const uint8_t *raw, size_t rawBytes, uint32_t w, uint32_t h, uint32_t stride,
                           uint32_t bayer, uint16_t *lin, size_t linCount, ErhaiIspAwbState *awb, float gain, uint32_t exposure,
                           ErhaiIspDenoiseBuf *dn, int is420v, uint8_t *plane0, size_t stride0, uint8_t *plane1, size_t stride1,
                           uint32_t dstW, uint32_t dstH)
{
  const Sm8750CameraLiveFrame f = testFrame(sensor, rawBytes, w, h, stride, bayer, 2u, gain, exposure);
  return erhaiIspRender(&f, raw, rawBytes, lin, linCount, awb, dn, is420v, plane0, stride0, plane1, stride1, dstW, dstH);
}

static inline int renderPlain(const uint8_t *raw, size_t rawBytes, uint32_t w, uint32_t h, uint32_t stride, uint32_t bayer,
                              uint32_t turn, uint16_t *lin, size_t linCount, ErhaiIspAwbState *awb, float gain,
                              ErhaiIspDenoiseBuf *dn, int is420v, uint8_t *plane0, size_t stride0, uint8_t *plane1,
                              size_t stride1, uint32_t dstW, uint32_t dstH)
{
  static const ErhaiIspOptics kPlain = {0u, {424, -132, -36, -68, 392, -68, -24, -132, 412}, {NULL, NULL, NULL, 0u, 0.0f}};
  const Sm8750CameraLiveFrame f = testFrame(0u, rawBytes, w, h, stride, bayer, turn, gain, 0u);
  return erhaiIspRenderWith(&kPlain, &f, raw, rawBytes, lin, linCount, awb, dn, is420v, plane0, stride0, plane1, stride1, dstW, dstH);
}
