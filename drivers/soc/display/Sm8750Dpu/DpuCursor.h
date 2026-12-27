// SPDX-License-Identifier: BSD-2-Clause-Patent
// DPU 12.0 hardware cursor plane at stage 6. The panel's: DMA4 on LM0+LM1 (the first DSI link) and, with a second link, DMA5 on
// LM2+LM3. The external output's: one DMA pipe on all its mixers.
// Register facts: Linux drm/msm/disp/dpu1/{catalog/dpu_12_0_sm8750.h,dpu_hw_lm.c,dpu_hw_mdss.h,dpu_hw_sspp.c,dpu_crtc.c}.
#pragma once
#include <stdint.h>
#include "DpuSurvey.h"

namespace sm8750dpu {
namespace cursor {

constexpr unsigned kStage = 6;                   // blend stage 6, above desktop stage 5
constexpr unsigned kMixers = 2 * kPanelLinks;    // the panel's
constexpr uint32_t kMixerMask = (1u << kMixers) - 1;
constexpr uint32_t kMaxDim = 512;
constexpr uint32_t kFormatValue = 0x000237ffu;   // linear BGRA8888 with SRCC3_EN (per-pixel alpha)
constexpr uint32_t kUnpackValue = 0x03020001u;   // B, G, R, A byte order (written to sm8750dpu::kUnpack)
constexpr uint32_t kOpModeValue = 1u << 31;      // MDSS_MDP_OP_PE_OVERRIDE (written to sm8750dpu::kOpMode)
constexpr uint32_t kConstAlphaValue = 0x03ff0000u; // DPU v12 combined 10-bit alpha: fg=0x3ff (1.0), bg=0
// DPU v12 straight-alpha coverage blend (dpu_hw_mdss.h + dpu_crtc.c DRM_MODE_BLEND_COVERAGE + color_out3):
// macOS WindowServer Layer 1 cursor IOSurfaces store unpremultiplied BGRA (observed in DRAM: 0x06555555, 0x2ac8c8c8).
// FG_ALPHA=FG_PIXEL(2<<0), BG_ALPHA=FG_PIXEL(2<<8), BG_INV_ALPHA(1<<10), COLOR_OUT3(1<<30).
constexpr uint32_t kBlendOpValue = 0x40000602u;
constexpr uint32_t kNoSource = 0xc0c0u;
constexpr uint32_t kCtlFlushBit = 1u << 17;
constexpr uint32_t kPixExt[3] = {0x100, 0x110, 0x120};  // SSPP_SW_PIX_EXT C0, C1/C2, C3

// One pipe of an output's cursor plane and what it draws on: the mixers it is staged in, whose shared coordinates start at column x of
// the output and hold width columns of it.
struct Side {
  unsigned pipe = 0, firstMixer = 0, mixers = 0;
  int32_t x = 0, width = 0;
  constexpr uint32_t source() const { return 0xc000u | kPipes[pipe].id; }   // a DMA pipe, rect 0
  constexpr uint32_t fetchBit() const { return 1u << kPipes[pipe].activeBit; }
  constexpr uint32_t flushBit() const { return 1u << kPipes[pipe].flushBit; }
  constexpr uint32_t stageFlush() const
  {
    uint32_t mask = flushBit() | kCtlFlushBit;
    for (unsigned m = 0; m < mixers; ++m) mask |= 1u << kLmFlushBit[firstMixer + m];
    return mask;
  }
};
struct Plane {
  uint32_t width = 0, height = 0;
  unsigned sides = 0;
  Side side[2];
};
constexpr Plane kPanelPlane{kPanelWidth, kPanelHeight, kPanelLinks,
                            {{8, 0, 2, 0, int32_t(kPanelWidth / kPanelLinks)},
                             {9, 2, 2, int32_t(kPanelWidth / kPanelLinks), int32_t(kPanelWidth / kPanelLinks)}}};

struct PipeDefaults {
  uint32_t fetchConfig = 0x00000087u;
  uint32_t qosCtrl = 0x00000001u;
  uint32_t dangerLut = 0x0003ffffu;   // Linux dpu_12_0_sm8750.h sm8750_perf_data.danger_lut_tbl[0] (linear)
  uint32_t safeLut = 0x0000fe00u;     // Linux dpu_12_0_sm8750.h sm8750_perf_data.safe_lut_tbl[0] (linear)
  uint32_t creqLut0 = 0x22335777u;    // Linux dpu_hw_catalog.c sc7180_qos_linear low 32 bits
  uint32_t creqLut1 = 0x00112222u;    // Linux dpu_hw_catalog.c sc7180_qos_linear high 32 bits
  uint32_t cdpCntl = 0x00000009u;     // Linux dpu_hw_util.c CDP_PRELOAD_AHEAD_64 | CDP_ENABLE
};

struct HalfTarget {
  bool active = false;
  uint32_t addr = 0, stride = 0;
  uint16_t srcX = 0, srcY = 0, outX = 0, outY = 0, w = 0, h = 0;
  bool operator==(const HalfTarget &o) const
  {
    if (!active && !o.active) return true;
    return active == o.active && addr == o.addr && stride == o.stride &&
           srcX == o.srcX && srcY == o.srcY && outX == o.outX && outY == o.outY && w == o.w && h == o.h;
  }
  uint32_t srcSize() const { return (uint32_t(h) << 16) | w; }
  uint32_t srcXy() const { return (uint32_t(srcY) << 16) | srcX; }
  uint32_t outSize() const { return (uint32_t(h) << 16) | w; }
  uint32_t outXy() const { return (uint32_t(outY) << 16) | outX; }
};

struct Target {
  HalfTarget half[2]{};
  bool dirtyPixels = false;  // force pipe flush even when geometry/addr match (in-place glyph redraw)
  bool visible() const { return half[0].active || half[1].active; }
  bool sameGeometry(const Target &o) const { return half[0] == o.half[0] && half[1] == o.half[1]; }
};

// Verify CTL0 drives two LMs a link (LM0+LM1 on INTF1, LM2+LM3 on INTF2) with idle DMA4/DMA5 and free stage 6.
inline bool capable(const Survey &s, int ctl, PipeDefaults *defaults)
{
  if (ctl != 0) return false;
  const CtlRegs &c = s.ctls[0];
  if ((c.layerActive & 0xfu) != kMixerMask) return false;
  if ((c.fetchActive | c.pipeActive) & (kPanelPlane.side[0].fetchBit() | kPanelPlane.side[1].fetchBit())) return false;
  for (unsigned m = 0; m < kMixers; ++m)
    if (s.lms[m].src[kStage] != kNoSource) return false;
  if (defaults) {
    *defaults = PipeDefaults{};
    defaults->fetchConfig = s.pipes[0].fetchConfig;
    defaults->qosCtrl = s.pipes[0].qos;
  }
  return true;
}

// Clip a cursor glyph to the output and split it at the seam between the plane's sides.
inline Target plan(const Plane &plane, uint32_t iova, uint32_t stride, uint32_t surfaceW, uint32_t surfaceH,
                   int32_t panelX, int32_t panelY, int32_t glyphX, int32_t glyphY, int32_t glyphW, int32_t glyphH,
                   bool dirtyPixels = true)
{
  Target out{};
  if (!iova || !stride || !surfaceW || !surfaceH || glyphW <= 0 || glyphH <= 0 ||
      glyphX < 0 || glyphY < 0 || uint64_t(glyphX) + uint64_t(glyphW) > surfaceW ||
      uint64_t(glyphY) + uint64_t(glyphH) > surfaceH)
    return out;
  const int64_t rawL = int64_t(panelX) + glyphX;
  const int64_t rawT = int64_t(panelY) + glyphY;
  const int64_t rawR = rawL + glyphW;
  const int64_t rawB = rawT + glyphH;
  const int64_t l = rawL < 0 ? 0 : rawL;
  const int64_t t = rawT < 0 ? 0 : rawT;
  const int64_t r = rawR > int64_t(plane.width) ? int64_t(plane.width) : rawR;
  const int64_t b = rawB > int64_t(plane.height) ? int64_t(plane.height) : rawB;
  if (l >= r || t >= b) return out;
  const uint16_t h = uint16_t(b - t);
  const uint16_t sy = uint16_t(t - panelY);
  const uint16_t oy = uint16_t(t);
  for (unsigned i = 0; i < plane.sides; ++i) {
    const Side &s = plane.side[i];
    const int64_t sl = l > s.x ? l : s.x, sr = r < s.x + s.width ? r : s.x + s.width;
    if (sl < sr)
      out.half[i] = HalfTarget{true, iova, stride, uint16_t(sl - panelX), sy, uint16_t(sl - s.x), oy, uint16_t(sr - sl), h};
  }
  out.dirtyPixels = dirtyPixels && out.visible();
  return out;
}

// Compute the exact CTL_FLUSH bits required to transition from `prev` to `next`.
inline uint32_t flushMask(const Plane &plane, const Target &prev, bool prevValid, const Target &next)
{
  uint32_t mask = 0;
  for (unsigned s = 0; s < plane.sides; ++s) {
    if (!prevValid) {
      mask |= plane.side[s].stageFlush();
      continue;
    }
    if (prev.half[s].active != next.half[s].active)
      mask |= plane.side[s].stageFlush();
    else if (next.half[s].active && (!(prev.half[s] == next.half[s]) || next.dirtyPixels))
      mask |= plane.side[s].flushBit();
  }
  return mask;
}

// A DMA pipe that was not in use: every word but its address, position and size, in Linux's reset values for 8-bit rows.
template <class Hw>
void startPipe(Hw &hw, uint64_t pipePa, const PipeDefaults &defs, uint32_t format)
{
  hw.wr(pipePa + kSrc1Addr, 0);
  hw.wr(pipePa + kSrc2Addr, 0);
  hw.wr(pipePa + kSrc3Addr, 0);
  hw.wr(pipePa + kYStride1, 0);
  hw.wr(pipePa + kMultirect, 0);
  hw.wr(pipePa + kConstColor, 0);
  hw.wr(pipePa + kFetchConfig, defs.fetchConfig);
  hw.wr(pipePa + kDangerLut, defs.dangerLut);
  hw.wr(pipePa + kSafeLut, defs.safeLut);
  hw.wr(pipePa + kCreqLut0, defs.creqLut0);
  hw.wr(pipePa + kCreqLut1, defs.creqLut1);
  hw.wr(pipePa + kCdpCntl, defs.cdpCntl);
  hw.wr(pipePa + kQosCtrl, defs.qosCtrl);
  hw.wr(pipePa + sm8750dpu::kSrcFormat, format);
  hw.wr(pipePa + sm8750dpu::kUnpack, kUnpackValue);
  hw.wr(pipePa + sm8750dpu::kOpMode, kOpModeValue);
  hw.wr(pipePa + kUbwcError, 1u << 31);
  for (uint32_t ext : kPixExt) {
    hw.wr(pipePa + ext, 0);
    hw.wr(pipePa + ext + 4, 0);
  }
}

// Program the plane's SSPP registers, its mixers' stage 6 blend/source registers, and the CTL's fetch/pipe active masks.
// Caller issues CTL_FLUSH with flushMask(plane, prev, prevValid, next) after barrier().
template <class Hw>
void program(Hw &hw, const Plane &plane, uint64_t ctlPa, const Target &prev, bool prevValid, const Target &next, const PipeDefaults &defs)
{
  for (unsigned s = 0; s < plane.sides; ++s) {
    const Side &side = plane.side[s];
    const HalfTarget &p = prev.half[s];
    const HalfTarget &n = next.half[s];
    const bool wasActive = prevValid && p.active;
    const auto stage = [&](unsigned m) { return kMdp + kLmBase + kLmStride * (side.firstMixer + m) + lmStage(kStage); };
    if (n.active) {
      const uint64_t pipePa = kMdp + kPipes[side.pipe].base;
      const bool start = !wasActive;
      if (start) startPipe(hw, pipePa, defs, kFormatValue);
      if (start || p.addr != n.addr) hw.wr(pipePa + kSrc0Addr, n.addr);
      if (start || p.stride != n.stride) hw.wr(pipePa + kYStride0, n.stride);
      if (start || p.srcSize() != n.srcSize()) {
        hw.wr(pipePa + kSrcSize, n.srcSize());
        for (uint32_t ext : kPixExt) hw.wr(pipePa + ext + 8, n.srcSize());
      }
      if (start || p.srcXy() != n.srcXy()) hw.wr(pipePa + kSrcXy, n.srcXy());
      if (start || p.outSize() != n.outSize()) hw.wr(pipePa + kOutSize, n.outSize());
      if (start || p.outXy() != n.outXy()) hw.wr(pipePa + kOutXy, n.outXy());
      if (start) {
        for (unsigned m = 0; m < side.mixers; ++m) {
          const uint64_t lm = stage(m);
          hw.wr(lm + kLmConstAlpha, kConstAlphaValue);
          hw.wr(lm + kLmBlendOp, kBlendOpValue);
          hw.wr(lm + kLmFgSrcSel, side.source());
        }
        hw.wr(ctlPa + kCtlFetchActive, hw.rd(ctlPa + kCtlFetchActive) | side.fetchBit());
        hw.wr(ctlPa + kCtlPipeActive, hw.rd(ctlPa + kCtlPipeActive) | side.fetchBit());
      }
    } else if (wasActive || !prevValid) {
      for (unsigned m = 0; m < side.mixers; ++m) {
        const uint64_t lm = stage(m);
        hw.wr(lm + kLmFgSrcSel, kNoSource);
        hw.wr(lm + kLmBlendOp, 0);
        hw.wr(lm + kLmConstAlpha, 0);
      }
      hw.wr(ctlPa + kCtlFetchActive, hw.rd(ctlPa + kCtlFetchActive) & ~side.fetchBit());
      hw.wr(ctlPa + kCtlPipeActive, hw.rd(ctlPa + kCtlPipeActive) & ~side.fetchBit());
    }
  }
}

}  // namespace cursor
}  // namespace sm8750dpu
