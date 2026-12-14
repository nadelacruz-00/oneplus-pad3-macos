// SPDX-License-Identifier: BSD-2-Clause-Patent
//
// Host tests for SM8750 DPU s2idle scanout stop/resume (SleepScanout.h) and its
// contract with Sm8750Gpu suspend floor withdrawal.

#include "SleepScanout.h"

#include <cstdint>
#include <cstdio>
#include <cstring>

using namespace sm8750dpu::sleep_scanout;

static unsigned gChecks = 0;
static unsigned gFailures = 0;

#define CHECK(cond)                                                                                              \
  do {                                                                                                           \
    ++gChecks;                                                                                                   \
    if (!(cond)) {                                                                                               \
      ++gFailures;                                                                                               \
      std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                                       \
    }                                                                                                            \
  } while (0)

struct FakeIntf {
  uint32_t te[2] = {1, 1};
  uint32_t st[2] = {1, 1};
  uint32_t cen[2] = {1, 1};
  uint32_t f[2] = {100, 100};
  uint32_t stopDelayMs[2] = {3, 4};
  uint32_t startDelayMs[2] = {2, 3};
  uint32_t elapsedStopMs[2] = {};
  uint32_t elapsedStartMs[2] = {};
  bool stuckOn[2] = {false, false};
  bool stuckOff[2] = {false, false};
  bool busDead = false;
  unsigned writes = 0;

  uint32_t rd(uint32_t off) const
  {
    if (busDead) return 0xffffffffu;
    const unsigned i = off / kIntfStride;
    const uint32_t reg = off % kIntfStride;
    if (i >= 2) return 0xffffffffu;
    if (reg == kIntfTe) return te[i];
    if (reg == kIntfStatus) return st[i];
    if (reg == kIntfCountEn) return cen[i];
    if (reg == kIntfFrames) return f[i];
    return 0;
  }

  void wr(uint32_t off, uint32_t v)
  {
    ++writes;
    const unsigned i = off / kIntfStride;
    const uint32_t reg = off % kIntfStride;
    if (i < 2 && reg == kIntfTe) {
      te[i] = v;
      if (v == 0) elapsedStopMs[i] = 0;
      else elapsedStartMs[i] = 0;
    }
  }

  void delayUs(uint32_t us)
  {
    const uint32_t ms = (us + 999u) / 1000u;
    for (int i = 0; i < 2; ++i) {
      if ((te[i] & 1u) == 0) {
        elapsedStopMs[i] += ms;
        if (!stuckOn[i] && elapsedStopMs[i] >= stopDelayMs[i]) st[i] = 0;
      } else {
        elapsedStartMs[i] += ms;
        if (!stuckOff[i] && elapsedStartMs[i] >= startDelayMs[i]) st[i] = 1;
      }
      if ((st[i] & 1u) && (cen[i] & 1u)) f[i] += (ms >= 8 ? ms / 8 : 1);
    }
  }
};

static void testPolicyAndGate()
{
  // Priority ordering: Sm8750Dpu PreSleep runs before Sm8750Gpu (100000); PostResume runs after Sm8750Gpu.
  CHECK(kPlatformActionPriority < 100000u);

  // Display policy checks
  CHECK(evaluatePolicy({false, false, false, false}) == PolicyAction::KeepRunning);
  CHECK(evaluatePolicy({true, false, false, false}) == PolicyAction::KeepRunning); // lit screen: NEVER stop!
  CHECK(evaluatePolicy({true, true, true, false}) == PolicyAction::KeepRunning);   // external display active
  CHECK(evaluatePolicy({true, true, true, true}) == PolicyAction::KeepRunning);    // external active overrides panel sleep
  CHECK(evaluatePolicy({true, true, false, true}) == PolicyAction::AlreadyStopped);
  CHECK(evaluatePolicy({true, true, false, false}) == PolicyAction::StopEngines);

  // Clock gate checks (including hardware-gated GCC_DISP_AHB_CBCR = 0x88000003)
  const char *why = nullptr;
  CHECK(clockGateOpen({0x00000001u, 0x80000000u, 0x00000001u, 0x00000001u}, &why) && !std::strcmp(why, "open"));
  CHECK(clockGateOpen({0x88000003u, 0x80000000u, 0x80000003u, 0x00000001u}, &why) && !std::strcmp(why, "open"));
  CHECK(!clockGateOpen({0x80000000u, 0x80000000u, 0x00000001u, 0x00000001u}, &why) && !std::strcmp(why, "gcc-disp-ahb"));
  CHECK(!clockGateOpen({0xffffffffu, 0x80000000u, 0x00000001u, 0x00000001u}, &why) && !std::strcmp(why, "gcc-disp-ahb"));
  CHECK(!clockGateOpen({0x88000003u, 0x00000000u, 0x00000001u, 0x00000001u}, &why) && !std::strcmp(why, "mdss-gdsc"));
  CHECK(!clockGateOpen({0x88000003u, 0xffffffffu, 0x00000001u, 0x00000001u}, &why) && !std::strcmp(why, "mdss-gdsc"));
  CHECK(!clockGateOpen({0x88000003u, 0x80000000u, 0x80000000u, 0x00000001u}, &why) && !std::strcmp(why, "mdss-clocks"));
  CHECK(!clockGateOpen({0x88000003u, 0x80000000u, 0x00000001u, 0x80000000u}, &why) && !std::strcmp(why, "mdss-clocks"));
}

static void testStopResumeLifecycle()
{
  // 1. Happy path: dual-DSI INTF1+INTF2 stop cleanly, then resume cleanly
  {
    FakeIntf hw;
    State st;
    auto rd = [&](uint32_t o) { return hw.rd(o); };
    auto wr = [&](uint32_t o, uint32_t v) { hw.wr(o, v); };
    auto dl = [&](uint32_t us) { hw.delayUs(us); };

    const Outcome s = stop(rd, wr, dl, true, "open", st);
    CHECK(s.ok && s.wroteMask == 3u && !std::strcmp(s.why, "stopped"));
    CHECK(st.stopped && st.stoppedMask == 3u && st.seq == 1u);
    CHECK(hw.te[0] == 0 && hw.te[1] == 0 && hw.st[0] == 0 && hw.st[1] == 0);

    const Outcome r = start(rd, wr, dl, st);
    CHECK(r.ok && r.wroteMask == 3u && !std::strcmp(r.why, "running"));
    CHECK(!st.stopped && st.stoppedMask == 0u);
    CHECK(hw.te[0] == 1 && hw.te[1] == 1 && hw.st[0] == 1 && hw.st[1] == 1);
    CHECK(r.after.f[0] > r.before.f[0] && r.after.f[1] > r.before.f[1]);
  }

  // 2. Already stopped engines: zero writes on both stop and start
  {
    FakeIntf hw;
    hw.te[0] = hw.te[1] = 0;
    hw.st[0] = hw.st[1] = 0;
    State st;
    auto rd = [&](uint32_t o) { return hw.rd(o); };
    auto wr = [&](uint32_t o, uint32_t v) { hw.wr(o, v); };
    auto dl = [&](uint32_t us) { hw.delayUs(us); };

    const Outcome s = stop(rd, wr, dl, true, "open", st);
    CHECK(s.ok && s.wroteMask == 0u && !std::strcmp(s.why, "already-stopped"));
    CHECK(st.stopped && st.stoppedMask == 0u && hw.writes == 0u);

    const Outcome r = start(rd, wr, dl, st);
    CHECK(r.ok && r.wroteMask == 0u && !std::strcmp(r.why, "nothing-to-start") && hw.writes == 0u);
  }

  // 3. Closed clock gate: zero INTF writes
  {
    FakeIntf hw;
    State st;
    auto rd = [&](uint32_t o) { return hw.rd(o); };
    auto wr = [&](uint32_t o, uint32_t v) { hw.wr(o, v); };
    auto dl = [&](uint32_t us) { hw.delayUs(us); };

    const Outcome s = stop(rd, wr, dl, false, "mdss-gdsc", st);
    CHECK(!s.ok && !st.stopped && st.stoppedMask == 0u && hw.writes == 0u && !std::strcmp(s.why, "mdss-gdsc"));
  }

  // 4. Dead bus (0xffffffff): zero INTF writes
  {
    FakeIntf hw;
    hw.busDead = true;
    State st;
    auto rd = [&](uint32_t o) { return hw.rd(o); };
    auto wr = [&](uint32_t o, uint32_t v) { hw.wr(o, v); };
    auto dl = [&](uint32_t us) { hw.delayUs(us); };

    const Outcome s = stop(rd, wr, dl, true, "open", st);
    CHECK(!s.ok && !st.stopped && hw.writes == 0u && !std::strcmp(s.why, "bus-reads-ones"));
  }

  // 5. Stuck engine fails to stop -> rolls back TE to original value so display is never left broken
  {
    FakeIntf hw;
    hw.stuckOn[1] = true;
    State st;
    auto rd = [&](uint32_t o) { return hw.rd(o); };
    auto wr = [&](uint32_t o, uint32_t v) { hw.wr(o, v); };
    auto dl = [&](uint32_t us) { hw.delayUs(us); };

    const Outcome s = stop(rd, wr, dl, true, "open", st);
    CHECK(!s.ok && !st.stopped && st.stoppedMask == 0u && !std::strcmp(s.why, "still-running"));
    CHECK(hw.te[0] == 1u && hw.te[1] == 1u); // restored!
  }
}

static void testMeasureRateAndFormat()
{
  // 1. Healthy ~120 Hz dual-DSI scanout over 200 ms window (24 frames -> 120 Hz)
  {
    FakeIntf hw;
    uint64_t now = 1000000ULL;
    auto rd = [&](uint32_t o) { return hw.rd(o); };
    auto sleepMs = [&](uint32_t ms) {
      now += uint64_t(ms) * 1000ULL;
      hw.f[0] += (ms * 120u) / 1000u;
      hw.f[1] += (ms * 120u) / 1000u;
    };
    auto nowUs = [&]() { return now; };
    const RateMeasurement m = measureRate(rd, sleepMs, nowUs, true, "open", 200u);
    CHECK(!m.clockClosed && !m.busDead && m.elapsedUs == 200000ULL);
    CHECK(m.intf[0].te == 1u && m.intf[0].st == 1u && m.intf[0].cen == 1u && m.intf[0].df == 24u && m.intf[0].hz == 120u);
    CHECK(m.intf[1].te == 1u && m.intf[1].st == 1u && m.intf[1].cen == 1u && m.intf[1].df == 24u && m.intf[1].hz == 120u);
    char line[200];
    formatRate(line, sizeof line, m);
    CHECK(!std::strcmp(line, "dt=200ms intf1[te=1 st=1 cen=1 df=24 hz=120] intf2[te=1 st=1 cen=1 df=24 hz=120]"));
  }

  // 2. Dead / POR-reset scanout (te=0 st=0 cen=0 df=0 hz=0)
  {
    FakeIntf hw;
    hw.te[0] = hw.te[1] = 0u;
    hw.st[0] = hw.st[1] = 0u;
    hw.cen[0] = hw.cen[1] = 0u;
    hw.f[0] = hw.f[1] = 0u;
    uint64_t now = 5000000ULL;
    auto rd = [&](uint32_t o) { return hw.rd(o); };
    auto sleepMs = [&](uint32_t ms) { now += uint64_t(ms) * 1000ULL; };
    auto nowUs = [&]() { return now; };
    const RateMeasurement m = measureRate(rd, sleepMs, nowUs, true, "open", 200u);
    CHECK(!m.clockClosed && !m.busDead);
    CHECK(m.intf[0].hz == 0u && m.intf[1].hz == 0u && m.intf[0].df == 0u);
    char line[200];
    formatRate(line, sizeof line, m);
    CHECK(!std::strcmp(line, "dt=200ms intf1[te=0 st=0 cen=0 df=0 hz=0] intf2[te=0 st=0 cen=0 df=0 hz=0]"));
  }

  // 3. Closed clock gate skips INTF reads and formats clk=<why>
  {
    FakeIntf hw;
    hw.busDead = true;
    unsigned reads = 0;
    uint64_t now = 0ULL;
    auto rd = [&](uint32_t o) { ++reads; return hw.rd(o); };
    auto sleepMs = [&](uint32_t ms) { now += uint64_t(ms) * 1000ULL; };
    auto nowUs = [&]() { return now; };
    const RateMeasurement m = measureRate(rd, sleepMs, nowUs, false, "mdss-gdsc", 200u);
    CHECK(m.clockClosed && !m.busDead && reads == 0u);
    char line[200];
    formatRate(line, sizeof line, m);
    CHECK(!std::strcmp(line, "clk=mdss-gdsc"));
  }

  // 4. Dead bus (0xffffffff) reports busDead and clk=bus-dead
  {
    FakeIntf hw;
    hw.busDead = true;
    uint64_t now = 0ULL;
    auto rd = [&](uint32_t o) { return hw.rd(o); };
    auto sleepMs = [&](uint32_t ms) { now += uint64_t(ms) * 1000ULL; };
    auto nowUs = [&]() { return now; };
    const RateMeasurement m = measureRate(rd, sleepMs, nowUs, true, "open", 200u);
    CHECK(!m.clockClosed && m.busDead);
    char line[200];
    formatRate(line, sizeof line, m);
    CHECK(!std::strcmp(line, "clk=bus-dead"));
  }

  // 5. Wrap-around of 32-bit frame counter computes unsigned delta accurately
  {
    FakeIntf hw;
    hw.f[0] = 0xfffffff4u;
    hw.f[1] = 0xfffffff4u;
    uint64_t now = 1000ULL;
    auto rd = [&](uint32_t o) { return hw.rd(o); };
    auto sleepMs = [&](uint32_t ms) {
      now += uint64_t(ms) * 1000ULL;
      hw.f[0] += 24u;
      hw.f[1] += 24u;
    };
    auto nowUs = [&]() { return now; };
    const RateMeasurement m = measureRate(rd, sleepMs, nowUs, true, "open", 200u);
    CHECK(m.intf[0].df == 24u && m.intf[0].hz == 120u && m.intf[1].df == 24u && m.intf[1].hz == 120u);
  }

  // 6. Clock gate closing during the 200 ms sleep window aborts before the second INTF MMIO read
  {
    FakeIntf hw;
    bool gateOpen = true;
    unsigned reads = 0;
    uint64_t now = 1000ULL;
    auto rd = [&](uint32_t o) { ++reads; return hw.rd(o); };
    auto sleepMs = [&](uint32_t ms) {
      now += uint64_t(ms) * 1000ULL;
      gateOpen = false;
      hw.busDead = true;
    };
    auto nowUs = [&]() { return now; };
    auto checkOpen = [&](const char **whyOut) {
      if (whyOut) *whyOut = gateOpen ? "open" : "mdss-gdsc";
      return gateOpen;
    };
    const RateMeasurement m = measureRateGate(rd, sleepMs, nowUs, checkOpen, 200u);
    CHECK(m.clockClosed && !m.busDead && reads == 8u);
    char line[200];
    formatRate(line, sizeof line, m);
    CHECK(!std::strcmp(line, "clk=mdss-gdsc"));
  }
}

int main()
{
  testPolicyAndGate();
  testStopResumeLifecycle();
  testMeasureRateAndFormat();
  if (gFailures) {
    std::fprintf(stderr, "sleep-scanout: %u failures in %u checks\n", gFailures, gChecks);
    return 1;
  }
  std::printf("sleep-scanout: ok (%u checks, 0 failures)\n", gChecks);
  return 0;
}
