// SPDX-License-Identifier: BSD-2-Clause-Patent
// QSEED register facts: Linux msm/dpu1 at 658c139dd9f3f51acd019545febb65f7a7956be2,
// dpu_hw_util.c, dpu_hw_sspp.c and catalog/dpu_12_0_sm8750.h. Independent implementation.
#pragma once
#include <stdint.h>

namespace sm8750dpu {
namespace scale {

constexpr uint32_t kUnit = 1u << 21;
constexpr uint32_t kMaxPhaseStep = (1u << 24) - 1;
constexpr uint32_t kQseed4Version = 0x3004;
constexpr uint32_t kPreloadH4V2 = (2u << 24) | (4u << 16) | (2u << 8) | 4u;
constexpr uint32_t kOpModeBilinearOpaque = (1u << 31) | (3u << 16) | (1u << 14) | 1u;

struct Axis {
  uint32_t first = 0, count = 0, step = 0, phase = 0;
};

// One global phase progression shared by all source-split pipes: no rounding seam.
inline bool axis(uint32_t source, uint32_t panel, uint32_t begin, uint32_t count, Axis &a)
{
  if (!source || !panel || !count || begin >= panel || count > panel - begin || source > 8192)
    return false;
  a.step = uint32_t((uint64_t(source) << 21) / panel);
  const uint64_t phase = uint64_t(begin) * a.step;
  a.first = uint32_t(phase >> 21);
  a.phase = uint32_t(phase & (kUnit - 1));
  const uint32_t needed = uint32_t((uint64_t(a.phase) + uint64_t(count - 1) * a.step) >> 21) + 2;
  a.count = needed < source - a.first ? needed : source - a.first;
  return a.step && a.step <= kMaxPhaseStep && a.count;
}

// Only these registers are changed. The exact boot state is restored, including
// previously disabled scaler configuration. Never touch version or coefficient RAM.
constexpr uint32_t kRegs[] = {
  0x000, 0x008, 0x038, 0x100, 0x104, 0x108, 0x110, 0x114, 0x118, 0x120, 0x124, 0x128,
  0xa04, 0xa10, 0xa14, 0xa18, 0xa1c, 0xa20, 0xa40, 0xa44, 0xa48, 0xa90, 0xa94, 0xa98, 0xa9c,
};
constexpr unsigned kCount = sizeof(kRegs) / sizeof(kRegs[0]);

struct Saved {
  uint32_t value[kCount] = {};
  uint32_t x = 0, y = 0, w = 0, h = 0;
  bool valid = false;
};

template <class Hw>
bool capture(Hw &hw, uint64_t b, Saved &s, uint32_t panelW, uint32_t panelH)
{
  if (hw.rd(b + 0xa00) != kQseed4Version)
    return false;
  for (unsigned i = 0; i < kCount; ++i)
    s.value[i] = hw.rd(b + kRegs[i]);
  const uint32_t src = s.value[0], xy = s.value[1], out = hw.rd(b + 0xc);
  s.x = xy & 0xffff;
  s.y = xy >> 16;
  s.w = src & 0xffff;
  s.h = src >> 16;
  s.valid = src == out && s.x + s.w <= panelW && s.y + s.h <= panelH && !(s.value[12] & 1);
  return s.valid;
}

template <class Hw>
void restore(Hw &hw, uint64_t b, const Saved &s)
{
  if (!s.valid)
    return;
  for (unsigned i = 0; i < kCount; ++i)
    hw.wr(b + kRegs[i], s.value[i]);
}

inline bool supported(const Saved &s, uint32_t sw, uint32_t sh, uint32_t pw, uint32_t ph)
{
  Axis x, y;
  return s.valid && axis(sw, pw, s.x, s.w, x) && axis(sh, ph, s.y, s.h, y);
}

template <class Hw>
void program(Hw &hw, uint64_t b, const Saved &s, uint32_t sw, uint32_t sh,
             uint32_t pw, uint32_t ph, uint32_t sx, uint32_t sy)
{
  Axis x, y;
  if (!axis(sw, pw, s.x, s.w, x) || !axis(sh, ph, s.y, s.h, y))
    return;
  const uint32_t size = (y.count << 16) | x.count;
  hw.wr(b + 0x000, size);
  hw.wr(b + 0x008, ((sy + y.first) << 16) | (sx + x.first));
  hw.wr(b + 0x038, s.value[2] | (1u << 31));  // explicit pixel-extension region
  for (unsigned c = 0; c < 3; ++c) {
    const uint32_t ext = 0x100 + c * 0x10;
    hw.wr(b + ext, 0);
    hw.wr(b + ext + 4, 0);
    hw.wr(b + ext + 8, size);
  }
  hw.wr(b + 0xa10, x.step);
  hw.wr(b + 0xa14, y.step);
  hw.wr(b + 0xa18, x.step);
  hw.wr(b + 0xa1c, y.step);
  hw.wr(b + 0xa20, kPreloadH4V2);  // QSEED4 preload H=4, V=2
  hw.wr(b + 0xa40, size);
  hw.wr(b + 0xa44, size);
  hw.wr(b + 0xa48, (s.h << 16) | s.w);
  hw.wr(b + 0xa90, x.phase);
  hw.wr(b + 0xa94, y.phase);
  hw.wr(b + 0xa98, x.phase);
  hw.wr(b + 0xa9c, y.phase);
  hw.wr(b + 0xa04, kOpModeBilinearOpaque);  // RGB8, bilinear, blend, scaler enabled; base is opaque
}

} // namespace scale
} // namespace sm8750dpu
