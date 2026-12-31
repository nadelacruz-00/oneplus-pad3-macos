// SPDX-License-Identifier: BSD-2-Clause-Patent
// The DSPPs' PCC, portable (tests/dpu_pcc_host.cpp). No floating point: the kernel has none.
//
// The PCC is a 3x3 matrix in each DSPP (DpuHw.h: S3.15, 0x8000 = 1.0, input R to outputs R,G,B at +0x10/+0x14/+0x18, G at
// +0x1c.., B at +0x28..; enable +0 bit 0), applied to the blended picture before the gamma block, latched with the frame by
// CTL_DSPP_n_FLUSH bit 4 + CTL_FLUSH bit 29. It works on the encoded values: Night Shift's brightness correction goes here, a matrix
// for linear light to the pipes' UCSC (DpuUcsc.h).
#pragma once
#include "DpuSlices.h"

namespace sm8750dpu {
namespace pcc {
using namespace slices;

constexpr int32_t kOne = 1 << 16;   // Q16.16
struct Matrix {
  int32_t m[3][3];   // [output][input], Q16.16
};
constexpr Matrix identity() { return Matrix{{{kOne, 0, 0}, {0, kOne, 0}, {0, 0, kOne}}}; }
inline bool same(const Matrix &a, const Matrix &b)
{
  for (unsigned o = 0; o < 3; ++o)
    for (unsigned i = 0; i < 3; ++i)
      if (a.m[o][i] != b.m[o][i]) return false;
  return true;
}
inline bool isIdentity(const Matrix &a) { return same(a, identity()); }

// Nine two's-complement S31.32 words, row-major [output][input], to Q16.16, half steps away from zero. False for one outside +-4.0.
constexpr int64_t kS3132Limit = 4ll << 32;
inline bool decodeS3132(const uint64_t raw[9], Matrix &m)
{
  for (unsigned k = 0; k < 9; ++k) {
    const int64_t v = int64_t(raw[k]);
    if (v > kS3132Limit || v < -kS3132Limit) return false;
    m.m[k / 3][k % 3] = v < 0 ? -int32_t((-v + 0x8000) >> 16) : int32_t((v + 0x8000) >> 16);
  }
  return true;
}

// Q16.16 -> the PCC's S3.15 in 18 bits (two's complement, as DpuSurvey.h's pccMilli reads it), rounded, saturated at +-4.
struct Words {
  uint32_t w[3][3] = {};
};
inline Words pccWords(const Matrix &m)
{
  Words r;
  for (unsigned o = 0; o < 3; ++o)
    for (unsigned i = 0; i < 3; ++i) {
      const int64_t q = m.m[o][i], v = q >= 0 ? (q + 1) / 2 : -((-q + 1) / 2);
      r.w[o][i] = uint32_t(v > 0x1ffff ? 0x1ffff : v < -0x20000 ? -0x20000 : v) & kPccWordMask;
    }
  return r;
}

struct Program {
  Words words{};
  bool enabled = false;
};

struct Apply {
  bool ok = false;
  const char *why = "";
  unsigned dspps = 0, stores = 0, refused = 0;
  int32_t latchUs = -1;
  uint32_t enable[kDsppCount] = {};
  uint32_t readback[kDsppCount][3][3] = {};   // [DSPP][output][input]
};
// Stage all DSPPs before the CTL flush at the next frame start, then read back each DSPP. pipes: the CTL_FLUSH bits of pipes the caller
// staged, for the same frame.
template <class Io>
Apply applyPrograms(Io &io, const LivePath &p, const Program (&programs)[kDsppCount], uint32_t pipes = 0)
{
  Apply a;
  a.dspps = p.dspps;
  if (!p.ok || p.ctl < 0) {
    a.why = p.why;
    return a;
  }
  if (!a.dspps) {
    a.why = "the CTL's LMs have no DSPP (LM4..7)";
    return a;
  }
  auto wr = [&](uint64_t pa, uint32_t v) {
    ++a.stores;
    if (!io.wr(pa, v)) ++a.refused;
  };
  for (unsigned d = 0; d < kDsppCount; ++d) {
    if (!((a.dspps >> d) & 1u)) continue;
    for (unsigned o = 0; o < 3; ++o)
      for (unsigned i = 0; i < 3; ++i) wr(pccReg(d, kPccCoef[o][i]), programs[d].words.w[o][i]);
    wr(pccReg(d, 0), programs[d].enabled);
  }
  for (unsigned d = 0; d < kDsppCount; ++d)
    if ((a.dspps >> d) & 1u) wr(ctlReg(unsigned(p.ctl), kCtlDspp0Flush + 4 * d), kDsppFlushPcc);
  if (a.refused) {
    a.why = "a PCC staging store was refused";
    return a;
  }
  if constexpr (kPanelCommand) io.beforeFlush();   // a command-mode panel's next frame carries the flush (DpuCommand.h)
  wr(ctlReg(unsigned(p.ctl), kCtlFlush), kFlushDspp | pipes);
  if constexpr (kPanelCommand) io.afterFlush();
  a.latchUs = waitFlush(io, unsigned(p.ctl), kFlushDspp | pipes, 60000);
  bool same = true;
  for (unsigned d = 0; d < kDsppCount; ++d) {
    if (!((a.dspps >> d) & 1u)) continue;
    a.enable[d] = io.rd(pccReg(d, 0));
    same &= (a.enable[d] & 1u) == unsigned(programs[d].enabled);
    for (unsigned o = 0; o < 3; ++o)
      for (unsigned i = 0; i < 3; ++i) {
        a.readback[d][o][i] = io.rd(pccReg(d, kPccCoef[o][i])) & kPccWordMask;
        same &= a.readback[d][o][i] == programs[d].words.w[o][i];
      }
  }
  if (a.refused) a.why = "the store guard refused a store";
  else if (a.latchUs < 0) a.why = "CTL_FLUSH bit 29 or a pipe's did not clear within 60 ms (are the engines running?)";
  else if (!same) a.why = "a PCC word did not read back";
  else {
    a.ok = true;
    a.why = "ok";
  }
  return a;
}

}  // namespace pcc
}  // namespace sm8750dpu
