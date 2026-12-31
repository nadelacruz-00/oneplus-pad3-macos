// SPDX-License-Identifier: BSD-2-Clause-Patent
// Origin: https://github.com/lenzhang/UniXNU-xiaomipad8pro commit 751a0a12a6169c1af1d1d9f3e2b7ae2a8bd004cb
// Shared user-space RAW10 ISP primitives; no floating point executes in the kernel.
#pragma once
#include <math.h>
#include <stddef.h>
#include <stdint.h>

// Q8, row by row for the output's R, G and B; every row sums to 256, so that neutral stays neutral.
typedef struct {
  int32_t rr, rg, rb;
  int32_t gr, gg, gb;
  int32_t br, bg, bb;
} ErhaiIspCcm;

typedef struct {
  const float (*gains)[13][17]; // of the sites R, Gr, Gb and B, in readout order
  const float (*warm)[13][17];  // under incandescent light, NULL when the stock tuning has one table for every light
  const float (*lux)[2];        // {lux index, share of (gain - 1) to keep}
  uint32_t luxCount;
  float outside; // share of the readout's columns on each side that the table leaves out
} ErhaiIspShadingTable;

// What the pictures of one camera module need; the board's CameraOptics.h has a table of them, kCameraOptics.
typedef struct {
  uint32_t position; // Sm8750CameraABI.h
  ErhaiIspCcm ccm;
  ErhaiIspShadingTable shading;
} ErhaiIspOptics;

// Unpack one 5-byte MIPI-packed RAW10 group into four 10-bit pixels.
static inline void sm8750Raw10Group(const uint8_t *g, uint32_t out[4])
{
  const uint32_t lo = g[4];
  out[0] = ((uint32_t)g[0] << 2) | (lo & 3u);
  out[1] = ((uint32_t)g[1] << 2) | ((lo >> 2) & 3u);
  out[2] = ((uint32_t)g[2] << 2) | ((lo >> 4) & 3u);
  out[3] = ((uint32_t)g[3] << 2) | ((lo >> 6) & 3u);
}

// Bayer site phase at row y, column x (Sm8750CameraABI.h: 0 RGGB, 1 GRBG, 2 GBRG, 3 BGGR):
// 0 = R, 1 = G on R-row, 2 = G on B-row, 3 = B.
static inline uint32_t sm8750BayerPhase(uint32_t bayer, uint32_t y, uint32_t x)
{
  return ((((y & 1u) << 1) | (x & 1u)) ^ (bayer & 3u));
}

// Row and column offset [0..1] of the R site within each 2x2 Bayer quad.
static inline void sm8750BayerRedOffset(uint32_t bayer, uint32_t *row, uint32_t *col)
{
  *row = (bayer >> 1) & 1u;
  *col = bayer & 1u;
}

// The Bayer order after `turn` quarter turns clockwise of an even-sized frame.
static inline uint32_t sm8750BayerTurned(uint32_t bayer, uint32_t turn)
{
  for (turn &= 3u; turn; --turn) bayer = (bayer & 1u) << 1 | ((bayer >> 1) ^ 1u);
  return bayer;
}

// The channel (0 R, 1 G, 2 B) at row y, column x.
static inline int sm8750BayerChannel(uint32_t bayer, uint32_t y, uint32_t x)
{
  return (int)((sm8750BayerPhase(bayer, y, x) + 1u) >> 1);
}

// IEC 61966-2-1 sRGB OETF on linear [0, 1] (maps NaN/negative to 0, >= 1 to 1).
static inline float sm8750SrgbOetf(float v)
{
  if (!(v > 0.f)) return 0.f;  // Also maps NaN to black before any integer conversion.
  if (v >= 1.f) return 1.f;
  return v <= 0.0031308f ? 12.92f * v : 1.055f * powf(v, 1.f / 2.4f) - 0.055f;
}
