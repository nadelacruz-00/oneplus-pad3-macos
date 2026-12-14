// SPDX-License-Identifier: BSD-2-Clause-Patent
// SM8750 DPU scanout sleep/wake state machine for s2idle (PreSleep / PostResume).
// Register offsets: Linux dpu_hw_intf.c, gcc-sm8750.c, dispcc-sm8750.c.
#pragma once
#include <stddef.h>
#include <stdint.h>
#ifdef KERNEL
#include <libkern/libkern.h>
#else
#include <stdio.h>
#endif

namespace sm8750dpu {
namespace sleep_scanout {

// Software priority (XNU iokit/Kernel/IOPlatformExpert.cpp; below package/Sm8750Gpu/board/Sm8750Gpu.cpp kActionPriority 100000).
constexpr uint32_t kPlatformActionPriority = 50000u;
constexpr uint64_t kGccDispPage = 0x00127000ull, kDispccPage = 0x0af08000ull, kIntfPage = 0x0ae36000ull;
constexpr uint32_t kGccDispPageSize = 0x1000u, kDispccPageSize = 0x2000u, kIntfPageSize = 0x2000u;
constexpr uint32_t kGccDispAhbOff = 0x004u, kDispccMdpOff = 0x010u, kDispccAhbOff = 0x0b0u, kDispccGdscOff = 0x1000u;
constexpr uint32_t kIntfStride = 0x1000u, kIntfTe = 0x000u, kIntfCountEn = 0x0a8u, kIntfFrames = 0x0acu, kIntfStatus = 0x26cu;
// Software confirmation windows (> 1 frame at 90/120 Hz) for Linux drivers/gpu/drm/msm/disp/dpu1/dpu_encoder_phys_vid.c enable_timing(0/1).
constexpr uint32_t kPollMaxMs = 40u, kConfirmWindowUs = 12000u;

struct DisplayPolicy { bool internalKnown = false, internalOff = false, externalActive = false, panelAlreadyStopped = false; };
enum class PolicyAction : uint8_t { KeepRunning = 0, AlreadyStopped = 1, StopEngines = 2 };

inline PolicyAction evaluatePolicy(const DisplayPolicy &p)
{
  if (!p.internalKnown || !p.internalOff || p.externalActive) return PolicyAction::KeepRunning;
  return p.panelAlreadyStopped ? PolicyAction::AlreadyStopped : PolicyAction::StopEngines;
}

inline bool branchUsable(uint32_t cbcr) { return cbcr != 0xffffffffu && (!(cbcr & 0x80000000u) || (cbcr & 3u) == 3u); }
inline bool gdscOn(uint32_t gdscr) { return gdscr != 0xffffffffu && (gdscr & 0x80000000u) != 0; }

struct GateRegs { uint32_t gccDispAhb = 0xffffffffu, mdssGdsc = 0xffffffffu, mdssAhb = 0xffffffffu, mdssMdp = 0xffffffffu; };

inline bool clockGateOpen(const GateRegs &g, const char **why)
{
  if (!branchUsable(g.gccDispAhb)) return why && (*why = "gcc-disp-ahb"), false;
  if (!gdscOn(g.mdssGdsc)) return why && (*why = "mdss-gdsc"), false;
  if (!branchUsable(g.mdssAhb) || !branchUsable(g.mdssMdp)) return why && (*why = "mdss-clocks"), false;
  if (why) *why = "open";
  return true;
}

struct IntfSample { uint32_t te[2] = {}, st[2] = {}, cen[2] = {}, f[2] = {}; };
inline bool engineStill(const IntfSample &a, const IntfSample &b, int i) { return !(b.st[i] & 1u) && (!(a.cen[i] & 1u) || a.f[i] == b.f[i]); }
inline bool engineMoving(const IntfSample &a, const IntfSample &b, int i) { return (b.st[i] & 1u) && (!(a.cen[i] & 1u) || a.f[i] != b.f[i]); }

struct State { uint32_t stoppedMask = 0; bool stopped = false; unsigned seq = 0; };
struct Outcome { bool ok = false; uint32_t wroteMask = 0; IntfSample before{}, after{}; const char *why = "ok"; };

template <class Rd>
inline IntfSample sampleIntf(Rd rd)
{
  IntfSample s;
  for (int i = 0; i < 2; ++i) {
    const uint32_t b = kIntfStride * uint32_t(i);
    s.te[i] = rd(b + kIntfTe); s.st[i] = rd(b + kIntfStatus);
    s.cen[i] = rd(b + kIntfCountEn); s.f[i] = rd(b + kIntfFrames);
  }
  return s;
}

template <class Rd, class Wr, class DelayUs>
inline Outcome stop(Rd rd, Wr wr, DelayUs delayUs, bool gateOpen, const char *gateWhy, State &st)
{
  Outcome out;
  ++st.seq; st.stoppedMask = 0; st.stopped = false;
  if (!gateOpen) { out.why = gateWhy ? gateWhy : "clock-gate"; return out; }
  const IntfSample a = sampleIntf(rd);
  out.before = a;
  if (a.st[0] == 0xffffffffu || a.st[1] == 0xffffffffu) { out.why = "bus-reads-ones"; return out; }
  uint32_t mask = (a.te[0] & 1u) | ((a.te[1] & 1u) << 1);
  for (int i = 0; i < 2; ++i)
    if (mask & (1u << i)) wr(kIntfStride * uint32_t(i) + kIntfTe, 0u);
  out.wroteMask = mask;
  for (uint32_t ms = 0; mask && ms < kPollMaxMs; ++ms) {
    delayUs(1000u);
    const IntfSample s = sampleIntf(rd);
    if (!(s.st[0] & 1u) && !(s.st[1] & 1u)) break;
  }
  const IntfSample b = sampleIntf(rd);
  delayUs(kConfirmWindowUs);
  const IntfSample c = sampleIntf(rd);
  out.after = c;
  if (!engineStill(b, c, 0) || !engineStill(b, c, 1)) {
    for (int i = 0; i < 2; ++i)
      if (mask & (1u << i)) wr(kIntfStride * uint32_t(i) + kIntfTe, a.te[i]);
    out.why = "still-running";
    return out;
  }
  st.stoppedMask = mask; st.stopped = true; out.ok = true;
  out.why = mask ? "stopped" : "already-stopped";
  return out;
}

template <class Rd, class Wr, class DelayUs>
inline Outcome start(Rd rd, Wr wr, DelayUs delayUs, State &st)
{
  Outcome out;
  const uint32_t mask = st.stoppedMask;
  out.wroteMask = mask; st.stoppedMask = 0; st.stopped = false;
  if (!mask) { out.ok = true; out.why = "nothing-to-start"; return out; }
  for (int i = 0; i < 2; ++i)
    if (mask & (1u << i)) wr(kIntfStride * uint32_t(i) + kIntfTe, 1u);
  for (uint32_t ms = 0; ms < kPollMaxMs; ++ms) {
    delayUs(1000u);
    const IntfSample s = sampleIntf(rd);
    if ((!(mask & 1u) || (s.st[0] & 1u)) && (!(mask & 2u) || (s.st[1] & 1u))) break;
  }
  const IntfSample a = sampleIntf(rd);
  delayUs(kConfirmWindowUs);
  const IntfSample b = sampleIntf(rd);
  out.before = a; out.after = b;
  out.ok = (!(mask & 1u) || engineMoving(a, b, 0)) && (!(mask & 2u) || engineMoving(a, b, 1));
  out.why = out.ok ? "running" : "not-running";
  return out;
}

struct IntfRate {
  uint32_t te = 0;
  uint32_t st = 0;
  uint32_t cen = 0;
  uint32_t f0 = 0;
  uint32_t f1 = 0;
  uint32_t df = 0;
  uint32_t hz = 0;
};

struct RateMeasurement {
  bool busDead = false;
  bool clockClosed = false;
  uint64_t elapsedUs = 0;
  const char *clockWhy = "open";
  IntfRate intf[2];
};

// Linux drivers/gpu/drm/msm/disp/dpu1/dpu_encoder_phys_vid.c: measure INTF frame counter over a bounded 200 ms window.
constexpr uint32_t kRateWindowMs = 200u;

template <class Rd, class SleepMs, class NowUs, class CheckOpen>
inline RateMeasurement measureRateGate(Rd rd, SleepMs sleepMs, NowUs nowUs, CheckOpen checkOpen,
                                       uint32_t windowMs = kRateWindowMs)
{
  RateMeasurement m{};
  const char *why = "open";
  if (!checkOpen(&why)) {
    m.clockWhy = why ? why : "closed";
    m.clockClosed = true;
    return m;
  }
  m.clockWhy = why ? why : "open";
  const uint64_t t0 = nowUs();
  for (unsigned i = 0; i < 2; ++i) {
    const uint32_t base = i * kIntfStride;
    m.intf[i].te = rd(base + kIntfTe);
    m.intf[i].st = rd(base + kIntfStatus);
    m.intf[i].cen = rd(base + kIntfCountEn);
    m.intf[i].f0 = rd(base + kIntfFrames);
    if (m.intf[i].te == 0xffffffffu && m.intf[i].st == 0xffffffffu) m.busDead = true;
  }
  if (m.busDead) return m;
  sleepMs(windowMs);
  why = "open";
  if (!checkOpen(&why)) {
    m.clockWhy = why ? why : "closed";
    m.clockClosed = true;
    return m;
  }
  const uint64_t t1 = nowUs();
  m.elapsedUs = (t1 > t0) ? (t1 - t0) : uint64_t(windowMs) * 1000ULL;
  for (unsigned i = 0; i < 2; ++i) {
    const uint32_t base = i * kIntfStride;
    const uint32_t te1 = rd(base + kIntfTe);
    const uint32_t st1 = rd(base + kIntfStatus);
    const uint32_t cen1 = rd(base + kIntfCountEn);
    const uint32_t f1 = rd(base + kIntfFrames);
    if (te1 == 0xffffffffu && st1 == 0xffffffffu) {
      m.busDead = true;
      return m;
    }
    m.intf[i].te = te1;
    m.intf[i].st = st1;
    m.intf[i].cen = cen1;
    m.intf[i].f1 = f1;
    m.intf[i].df = uint32_t(f1 - m.intf[i].f0);
    m.intf[i].hz = m.elapsedUs
                       ? uint32_t((uint64_t(m.intf[i].df) * 1000000ULL + m.elapsedUs / 2ULL) / m.elapsedUs)
                       : 0u;
  }
  return m;
}

template <class Rd, class SleepMs, class NowUs>
inline RateMeasurement measureRate(Rd rd, SleepMs sleepMs, NowUs nowUs, bool clockOpen, const char *clockWhy,
                                   uint32_t windowMs = kRateWindowMs)
{
  return measureRateGate(
      rd, sleepMs, nowUs,
      [clockOpen, clockWhy](const char **whyOut) {
        if (whyOut) *whyOut = clockWhy ? clockWhy : (clockOpen ? "open" : "closed");
        return clockOpen;
      },
      windowMs);
}

inline void formatRate(char *buf, size_t sz, const RateMeasurement &m)
{
  if (!buf || !sz) return;
  if (m.clockClosed) {
    snprintf(buf, sz, "clk=%s", m.clockWhy ? m.clockWhy : "closed");
    return;
  }
  if (m.busDead) {
    snprintf(buf, sz, "clk=bus-dead");
    return;
  }
  const unsigned dtMs = static_cast<unsigned>((m.elapsedUs + 500ULL) / 1000ULL);
  snprintf(buf, sz,
           "dt=%ums intf1[te=%x st=%x cen=%x df=%u hz=%u] intf2[te=%x st=%x cen=%x df=%u hz=%u]",
           dtMs,
           m.intf[0].te, m.intf[0].st, m.intf[0].cen, m.intf[0].df, m.intf[0].hz,
           m.intf[1].te, m.intf[1].st, m.intf[1].cen, m.intf[1].df, m.intf[1].hz);
}

}  // namespace sleep_scanout
}  // namespace sm8750dpu
