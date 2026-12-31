// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host test of the panel's colour (DpuPcc.h and DpuNightShift.h):
//   - macOS's fixed matrix: two's-complement S31.32 words, the +-4 limit, rounding to Q16.16;
//   - the PCC's S3.15 words: rounding, saturation, negative coefficients;
//   - the stores on the register model: both DSPPs of the path identical, enable, CTL_DSPP0/1_FLUSH bit 4, CTL_FLUSH bit 29,
//     latched at the next frame, read back, nothing else written; the survey's decoder reads the words back as written;
//   - location 9's matrix in the pipes' UCSC (DpuUcsc.h): Qualcomm's own coefficients, the colours a gamma 2.2 pipeline gives, every
//     pipe of the panel in the flush of the PCC, the correction alone in the PCC, replay and restore.
//   c++ -std=c++20 -Wall -Wextra -Werror -I.. dpu_pcc_host.cpp -o /tmp/dpu_pcc_host && /tmp/dpu_pcc_host
#include "DpuPcc.h"
#include "DpuNightShift.h"
#include "dpu_model.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <initializer_list>

using namespace sm8750dpu;
using namespace sm8750dpu::pcc;
static int failures;
static int32_t fromMilli(int32_t m) { return int32_t((int64_t(m) * kOne + (m >= 0 ? 500 : -500)) / 1000); }
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)

static Matrix diagonal(int32_t r, int32_t g, int32_t b) { return {{{r, 0, 0}, {0, g, 0}, {0, 0, b}}}; }
template <class Io>
static Apply apply(Io &io, const LivePath &p, const Matrix &m)   // the same on every DSPP
{
  Program programs[kDsppCount];
  for (Program &program : programs) program = {pccWords(m), true};
  return applyPrograms(io, p, programs);
}

static uint64_t s3132(double v)   // two's complement
{
  return uint64_t(int64_t(std::llround(v * 4294967296.0)));
}
static uint64_t signMagnitude(double v)
{
  const uint64_t m = uint64_t(std::llround(std::fabs(v) * 4294967296.0));
  return v < 0 ? m | (1ull << 63) : m;
}

static const uint64_t kUnity[9] = {1ull << 32, 0, 0, 0, 1ull << 32, 0, 0, 0, 1ull << 32};

static void testDecode()
{
  uint64_t raw[9];
  std::memcpy(raw, kUnity, sizeof raw);
  Matrix m;
  const auto word = [&](uint64_t w) {   // output R from input G
    raw[1] = w;
    return decodeS3132(raw, m);
  };
  CHECK(decodeS3132(raw, m) && isIdentity(m));
  raw[4] = s3132(0.5);
  raw[8] = s3132(0.45);
  CHECK(word(0) && same(m, diagonal(kOne, 32768, 29491)));   // 0.45 * 65536 = 29491.2
  CHECK(word(s3132(-0.25)) && m.m[0][1] == -16384);
  CHECK(word(s3132(4)) && m.m[0][1] == 4 * kOne && word(s3132(-4)) && m.m[0][1] == -4 * kOne);
  CHECK(word(0x8000) && m.m[0][1] == 1 && word(0x7fff) && m.m[0][1] == 0 && word(0ull - 0x8000) && m.m[0][1] == -1);   // half a step
  for (uint64_t outside : std::initializer_list<uint64_t>{
         uint64_t(kS3132Limit) + 1, 0ull - uint64_t(kS3132Limit) - 1, s3132(4.5), s3132(-4.5), signMagnitude(-0.125),
         0x7fffffffffffffffull, 0x8000000000000000ull, 0x7ff8000000000000ull})
    CHECK(!word(outside));
}

static void testWords()
{
  Words w = pccWords(identity());
  CHECK(w.w[0][0] == 0x8000 && w.w[1][1] == 0x8000 && w.w[2][2] == 0x8000 && w.w[0][1] == 0 && w.w[2][0] == 0);
  w = pccWords(diagonal(kOne / 2, 3, 4 * kOne));
  CHECK(w.w[0][0] == 0x4000 && w.w[1][1] == 2 && w.w[2][2] == 0x1ffff);   // 3/2 rounds to 2; 4.0 saturates
  w = pccWords(diagonal(-kOne / 2, -4 * kOne, -8 * kOne));
  CHECK(w.w[0][0] == 0x3c000 && pccMilli(w.w[0][0]) == -500 && w.w[1][1] == 0x20000 && w.w[2][2] == 0x20000);
  w = pccWords(diagonal(INT32_MAX, INT32_MIN, -1));
  CHECK(w.w[0][0] == 0x1ffff && w.w[1][1] == 0x20000 && w.w[2][2] == 0x3ffff);
}

static void testApply()
{
  model::Dpu m;
  m.sleepMs(3);
  const LivePath p = readPath(m);
  CHECK(p.ok && p.dspps == 0x3);
  const size_t before = m.stores.size();
  Apply a = apply(m, p, identity());
  CHECK(a.ok && a.refused == 0 && a.dspps == 0x3 && a.latchUs >= 0 && a.latchUs < 9000);
  CHECK(m.stores.size() - before == 2 * 10 + 3 && a.stores == 23);
  for (unsigned d = 0; d < 2; ++d) {
    CHECK(m.pccActive[d][0] == 1 && m.pccActive[d][0x10 / 4] == 0x8000 && m.pccActive[d][0x20 / 4] == 0x8000 &&
          m.pccActive[d][0x30 / 4] == 0x8000 && m.pccActive[d][0x14 / 4] == 0);
    CHECK(m.pccActive[d][1] == 0 && m.pccActive[d][2] == 0 && m.pccActive[d][3] == 0);   // the constants are not written
  }
  CHECK(m.storesTo(pccReg(2, 0)) == 0 && m.storesTo(pccReg(3, 0x10)) == 0);             // DSPP2/3 untouched
  CHECK(m.firstStore(ctlReg(0, kCtlDspp0Flush), kDsppFlushPcc) >= 0 && m.firstStore(ctlReg(0, kCtlDspp0Flush + 4), kDsppFlushPcc) >= 0);
  CHECK(m.firstStore(ctlReg(0, kCtlFlush), kFlushDspp) > m.firstStore(ctlReg(0, kCtlDspp0Flush + 4), kDsppFlushPcc));
  CHECK(m.firstStore(pccReg(0, 0), 1) > m.firstStore(pccReg(0, 0x30), 0x8000));   // the matrix before the enable
  // a warm white point with an off-diagonal term: both halves the same, read back by the survey's decoder as written
  Matrix warm = diagonal(kOne, fromMilli(867), fromMilli(696));
  warm.m[0][1] = kOne / 8;
  a = apply(m, p, warm);
  CHECK(a.ok);
  for (unsigned d = 0; d < 2; ++d) {
    DsppRegs r{};
    for (unsigned k = 0; k < 13; ++k) r.pcc[k] = m.pccActive[d][k];
    const PccView v = viewPcc(r);
    CHECK(v.enabled && !v.identity && v.m[0][0] == 1000 && v.m[0][1] == 125 && v.m[1][0] == 0 && v.m[1][1] == 867 && v.m[2][2] == 696);
  }
  CHECK(std::memcmp(m.pccActive[0], m.pccActive[1], sizeof m.pccActive[0]) == 0);
  CHECK(m.refused.empty());
  CHECK(!m.anyStoreIn(kTlmm, 0x200000) && !m.anyStoreIn(kDsi[0], 0x3000) && !m.anyStoreIn(kMdp + kIntfBase, 0x4000));
  {   // engines stopped: the flush cannot latch (the caller keeps the matrix for the wake)
    model::Dpu s;
    s.sleepMs(2);
    const LivePath q = readPath(s);
    s.running = false;
    const Apply b = apply(s, q, identity());
    CHECK(!b.ok && std::strstr(b.why, "bit 29"));
    s.running = true;   // the next frame takes what was pending
    s.sleepMs(9);
    CHECK(s.pccActive[0][0] == 1 && s.ctlFlush == 0);
  }
  {   // a path whose LMs have no DSPP: refused, nothing written
    model::Dpu s;
    s.regs[ctlReg(0, kCtlLayerActive)] = 0x30;   // LM4 + LM5
    s.sleepMs(2);
    const LivePath q = readPath(s);
    CHECK(q.ok && q.dspps == 0);
    const Apply b = apply(s, q, identity());
    CHECK(!b.ok && s.stores.empty());
  }
  {   // LM2 + LM3: DSPP2 + DSPP3
    model::Dpu s;
    s.regs[ctlReg(0, kCtlLayerActive)] = 0xc;
    s.sleepMs(2);
    const LivePath q = readPath(s);
    CHECK(q.dspps == 0xc && apply(s, q, identity()).ok && s.storesTo(pccReg(2, 0)) == 1 && s.storesTo(pccReg(0, 0)) == 0);
  }
}

static double fromHalf(uint32_t h)
{
  const int e = int(h >> 10 & 31);
  const double m = double(h & 1023) / 1024, v = e ? std::ldexp(1 + m, e - 15) : std::ldexp(m, -14);
  return h & 0x8000 ? -v : v;
}
struct Rgb {
  double c[3];
};
// What a pipe's UCSC and a DSPP's PCC make of an encoded colour, by the latched words. A negative result of the matrix counts as 0.
static Rgb shown(const model::Dpu &io, unsigned pipe, Rgb in, unsigned dspp = 0, unsigned rect = 0)
{
  const uint32_t *w = io.ucscActive[pipe][rect], *pcc = io.pccActive[dspp];
  Rgb out = in;
  if (w[0]) {
    CHECK(w[0] == 0x00300256);   // gamma 2.2 both ways, the matrix, both conversions
    for (unsigned o = 0; o < 3; ++o) {
      double v = fromHalf(w[2 + 2 * o] >> 16);
      const uint32_t gain[3] = {w[1 + 2 * o] & 0xffff, w[1 + 2 * o] >> 16, w[2 + 2 * o] & 0xffff};
      for (unsigned i = 0; i < 3; ++i) {
        const double lo = fromHalf(w[7 + i] & 0xffff), hi = fromHalf(w[7 + i] >> 16);
        v += fromHalf(gain[i]) * std::fmin(std::fmax(std::pow(in.c[i], 2.2), lo), hi);
      }
      out.c[o] = std::pow(std::fmin(std::fmax(v, 0), 1), 1 / 2.2);
    }
  }
  if (!(pcc[0] & 1u)) return out;
  Rgb r{};
  for (unsigned o = 0; o < 3; ++o)
    for (unsigned i = 0; i < 3; ++i) r.c[o] += pccSignedQ15(pcc[kPccCoef[o][i] / 4]) / 32768.0 * out.c[i];
  return r;
}
static bool near(const Rgb &a, const Rgb &b, double codes)
{
  bool ok = true;
  for (unsigned o = 0; o < 3; ++o) ok &= std::fabs(a.c[o] - b.c[o]) * 255 <= codes;
  return ok;
}
// The colour a matrix for linear light asks for.
static Rgb exact(const uint64_t (&raw)[9], Rgb in)
{
  Rgb r{};
  for (unsigned o = 0; o < 3; ++o) {
    double v = 0;
    for (unsigned i = 0; i < 3; ++i) v += double(int64_t(raw[3 * o + i])) / 4294967296.0 * std::pow(in.c[i], 2.2);
    r.c[o] = std::pow(std::fmin(std::fmax(v, 0), 1), 1 / 2.2);
  }
  return r;
}

constexpr uint32_t kQuadPipes = 0xf0000;   // CTL_FETCH_PIPE_ACTIVE: VIG0..3
constexpr unsigned kCursorPipes[2] = {8, 9};
static const uint64_t kBlank[9] = {};
static const uint64_t kWarm[9] = {s3132(1), s3132(0.125), 0, s3132(-0.25), s3132(0.75), 0, 0, 0, s3132(0.5)};
static const uint32_t kWarmWords[kUcscWords] = {0x00300256, 0x30003c00, 0, 0x3a00b400, 0, 0, 0x3800,
                                                0x3c000000, 0x3c000000, 0x3c000000, 0x3c000000};

static void testUcscWords()
{
  // Qualcomm's coefficients (sde-drm/drm_plane.cpp csc_fp16_convert) from the primaries' matrices, within a step of a half float.
  const struct {
    double m[9];
    uint32_t want[9];
  } vendor[] = {
    {{.822462, .177538, 0, .033194, .966806, 0, .017083, .072397, .910520}, {0x3a94, 0x31ae, 0, 0x2840, 0x3bbc, 0, 0x2460, 0x2ca2, 0x3b49}},
    {{.627404, .329283, .043313, .069097, .919540, .011362, .016391, .088013, .895595},
     {0x3905, 0x3545, 0x2988, 0x2c6d, 0x3b58, 0x21d8, 0x2434, 0x2da3, 0x3b2a}},
  };
  for (const auto &v : vendor) {
    Matrix m{};
    for (unsigned k = 0; k < 9; ++k) m.m[k / 3][k % 3] = int32_t(std::lround(v.m[k] * kOne));
    const ucsc::Words w = ucsc::words(m);
    for (unsigned k = 0; k < 9; ++k) {
      const uint32_t word = w.w[1 + 2 * (k / 3) + (k % 3 == 2)], got = k % 3 == 1 ? word >> 16 : word & 0xffff;
      CHECK(std::fabs(fromHalf(got) - fromHalf(v.want[k])) < .003);
      if (k == 0 || k == 1) CHECK(got == v.want[k]);
    }
    CHECK(!(w.w[2] >> 16) && !(w.w[4] >> 16) && !(w.w[6] >> 16));   // no offsets
  }
  CHECK(ucsc::half(0) == 0 && ucsc::half(kOne) == 0x3c00 && ucsc::half(-kOne / 2) == 0xb800 && ucsc::half(4 * kOne) == 0x4400);
  CHECK(ucsc::half(2 * kOne - 1) == 0x4000);   // the mantissa rounds up into the exponent
  for (int32_t q = -4 * kOne; q <= 4 * kOne; q += q > -5000 && q < 5000 ? 1 : 97)
    CHECK(std::fabs(fromHalf(ucsc::half(q)) - double(q) / kOne) <= std::fabs(double(q) / kOne) / 2048);
}

struct ReadbackFault : model::Dpu {
  bool corruptOnce = false;
  uint32_t rd(uint64_t at)
  {
    const uint32_t value = model::Dpu::rd(at);
    if (corruptOnce && at == pccReg(1, 0x1c)) {
      corruptOnce = false;
      return value ^ 1;
    }
    return value;
  }
};

struct RefusedStore : model::Dpu {
  bool wr(uint64_t at, uint32_t v) { return at != ucscReg(1, 0, 3) && model::Dpu::wr(at, v); }
};

static bool ucscIs(const model::Dpu &io, std::initializer_list<unsigned> pipes, const uint32_t (&want)[kUcscWords])
{
  bool ok = true;
  for (unsigned p : pipes) ok &= std::memcmp(io.ucscActive[p][0], want, sizeof want) == 0;
  return ok;
}

static void testNightShift()
{
  NightShift state;
  CHECK(state.neutral() && state.ucsc() == ucsc::Words{});
  uint64_t raw[9] = {s3132(5), 0, 0, 0, s3132(1), 0, 0, 0, s3132(1)};
  CHECK(state.setMatrix(raw) == NightShift::Input::invalid && state.setMatrix(kBlank) == NightShift::Input::blank && state.neutral());
  CHECK(state.setMatrix(kUnity) == NightShift::Input::accepted && state.neutral());
  CHECK(state.setMatrix(kWarm) == NightShift::Input::accepted && !state.neutral());
  const ucsc::Words warm = state.ucsc();
  CHECK(std::memcmp(warm.w, kWarmWords, sizeof kWarmWords) == 0);
  std::memcpy(raw, kWarm, sizeof raw);
  raw[3] = signMagnitude(-0.25);
  CHECK(state.setMatrix(raw) == NightShift::Input::invalid && state.ucsc() == warm);
  raw[3] = s3132(-4.5);
  CHECK(state.setMatrix(raw) == NightShift::Input::invalid && state.ucsc() == warm);
  CHECK(state.setMatrix(kBlank) == NightShift::Input::blank && state.ucsc() == warm);

  ReadbackFault io;
  io.pccShadow[0][4] = io.pccActive[0][4] = 0x1234;   // disabled firmware state with different dormant coefficients
  io.pccShadow[1][4] = io.pccActive[1][4] = 0x5678;
  const LivePath path = readPath(io);
  PanelPcc base;
  CHECK(capturePanelPcc(io, path, base) && io.stores.empty());
  PanelPcc last = base;
  io.corruptOnce = true;
  auto update = updateNightShift(io, path, nightShiftPrograms(base, state), last, false);
  CHECK(update.attempted && !update.result.ok && update.restored && same(last, base));
  CHECK(!io.ucscActive[0][0][0] && !io.ucscActive[1][0][0]);
  const unsigned flushes = io.storesTo(ctlReg(0, kCtlFlush));
  update = updateNightShift(io, path, nightShiftPrograms(base, state), last, false);
  CHECK(update.result.ok && ucscIs(io, {0, 1}, kWarmWords));
  CHECK(io.storesTo(ctlReg(0, kCtlFlush)) == flushes + 1);   // both blocks in one frame
  CHECK(io.pccActive[0][0] == 0 && io.pccActive[0][4] == 0x1234 && io.pccActive[1][4] == 0x5678);   // the PCC stays the base
  CHECK(io.storesTo(pccReg(2, 0)) == 0 && io.storesTo(ucscReg(2, 0, 0)) == 0);

  // A refused store: nothing is flushed.
  RefusedStore refusing;
  PanelPcc before = base;
  update = updateNightShift(refusing, path, nightShiftPrograms(base, state), before, false);
  CHECK(update.attempted && !update.result.ok && same(before, base) && !refusing.ucscActive[0][0][0]);
  CHECK(std::strstr(update.result.why, "UCSC store"));

  // A slider operation with no callbacks leaves the last colour in place. A repeat also needs no stores.
  CHECK(!updateNightShift(io, path, nightShiftPrograms(base, state), last, false).attempted);
  // Another matrix with the same correction changes the UCSC alone.
  std::memcpy(raw, kWarm, sizeof raw);
  raw[8] = s3132(0.75);
  CHECK(state.setMatrix(raw) == NightShift::Input::accepted);
  CHECK(updateNightShift(io, path, nightShiftPrograms(base, state), last, false).result.ok && io.ucscActive[1][0][6] == 0x3a00);
  // Slot 314 alone scales the PCC and leaves the matrix.
  state.setCorrection(kOne / 2);
  CHECK(updateNightShift(io, path, nightShiftPrograms(base, state), last, false).result.ok);
  for (unsigned d = 0; d < 2; ++d)
    for (unsigned k = 0; k < 9; ++k) CHECK(io.pccActive[d][0] == 1 && io.pccActive[d][4 + k] == (k % 4 == 0 ? 0x4000u : 0u));
  CHECK(io.ucscActive[0][0][6] == 0x3a00);

  // Power blanking keeps the colour. Both wake and mode-set replay it after a hardware reset.
  CHECK(state.setMatrix(kBlank) == NightShift::Input::blank);
  for (unsigned event = 0; event < 2; ++event) {
    for (unsigned d = 0; d < 2; ++d) {
      io.pccShadow[d][0] = io.pccActive[d][0] = 0;
      for (unsigned k = 0; k < kUcscWords; ++k) io.regs[ucscReg(d, 0, k)] = io.ucscActive[d][0][k] = 0;
    }
    CHECK(updateNightShift(io, path, nightShiftPrograms(base, state), last, true).result.ok);
    CHECK(io.pccActive[0][0] == 1 && io.ucscActive[0][0][0] == 0x00300256 && io.ucscActive[1][0][6] == 0x3a00);
  }
  CHECK(state.setMatrix(kUnity) == NightShift::Input::accepted && state.neutral());
  CHECK(updateNightShift(io, path, nightShiftPrograms(base, state), last, false).result.ok && same(last, base));
  CHECK(io.pccActive[0][0] == 0 && io.pccActive[1][0] == 0 && !io.ucscActive[0][0][0] && !io.ucscActive[1][0][0]);
  CHECK(io.pccActive[0][4] == 0x1234 && io.pccActive[1][4] == 0x5678);

  // An enabled base keeps its matrix, also under the correction, whose product stops at the PCC's range.
  base.dspp[0] = {pccWords(diagonal(kOne / 2, kOne, kOne)), true};
  base.dspp[0].words.w[2][0] = 0x3e000;   // firmware blue from red = -0.25
  CHECK(nightShiftPrograms(base, state).dspp[0].words.w[0][0] == 0x4000);
  CHECK(state.setMatrix(kWarm) == NightShift::Input::accepted);
  CHECK(nightShiftPrograms(base, state).dspp[0].words.w[0][0] == 0x4000 && nightShiftPrograms(base, state).ucsc == warm);
  state.setCorrection(kOne / 2);
  CHECK(nightShiftPrograms(base, state).dspp[0].words.w[2][0] == 0x3f000);
  state.setCorrection(6 * kOne);
  CHECK(nightShiftPrograms(base, state).dspp[0].words.w[0][0] == 0x18000);
  state.setCorrection(UINT32_MAX);
  CHECK(state.corrected(base.dspp[0].enabled ? diagonal(kOne, -kOne, 0) : identity()).m[1][1] == -4 * kOne);
  state.setCorrection(0);
  CHECK(same(state.corrected(identity()), Matrix{}) && !state.neutral());
  CHECK(state.setMatrix(kBlank) == NightShift::Input::blank && !state.neutral());
  CHECK(state.setMatrix(kUnity) == NightShift::Input::accepted && state.neutral());   // and the correction with it

  // A correction that arrives before the first matrix is kept with it, and goes with the identity.
  NightShift pending;
  pending.setCorrection(kOne / 2);
  CHECK(pending.setMatrix(kWarm) == NightShift::Input::accepted && pending.ucsc() == warm);
  CHECK(same(pending.corrected(identity()), diagonal(kOne / 2, kOne / 2, kOne / 2)));
  CHECK(pending.setMatrix(kUnity) == NightShift::Input::accepted && pending.neutral());

  // A PCC the boot left on with the identity stays on, whatever the matrix.
  model::Dpu enabled;
  const LivePath enabledPath = readPath(enabled);
  CHECK(apply(enabled, enabledPath, identity()).ok);
  PanelPcc enabledBase;
  CHECK(capturePanelPcc(enabled, enabledPath, enabledBase));
  PanelPcc enabledLast = enabledBase;
  for (const auto *matrix : {&kWarm, &kUnity}) {
    CHECK(state.setMatrix(*matrix) == NightShift::Input::accepted);
    CHECK(updateNightShift(enabled, enabledPath, nightShiftPrograms(enabledBase, state), enabledLast, false).result.ok);
    for (unsigned d = 0; d < 2; ++d)
      for (unsigned k = 0; k < 9; ++k)
        CHECK(enabled.pccActive[d][0] == 1 && enabled.pccActive[d][4 + k] == (k % 4 == 0 ? 0x8000u : 0u));
  }

  LivePath incomplete = path;
  incomplete.dspps = 1;
  CHECK(!capturePanelPcc(io, incomplete, base));
  CHECK(!updateNightShift(io, incomplete, last, last, true).attempted);
}

static void testNightShiftQuadLm()
{
  // 4-LM quad-pipe panel path (LM0+LM1+LM2+LM3 -> DSPP0..DSPP3, mask 0xf).
  model::Dpu io;
  io.regs[ctlReg(0, kCtlLayerActive)] = 0xf;
  io.regs[ctlReg(0, kCtlFetchActive)] = kQuadPipes;
  io.regs[kMdp + kPipes[2].base + kMultirect] = 1;   // VIG2 scans a second rect
  const LivePath path = readPath(io);
  CHECK(path.ok && path.lms == 0xf && path.dspps == 0xf);

  // Distinct bypassed residues across all four DSPPs must survive capture and neutral restore.
  for (unsigned d = 0; d < kDsppCount; ++d)
    io.pccActive[d][4] = io.pccShadow[d][4] = 0x1111u * (d + 1);

  // Non-zero constant offset in a bypassed high DSPP (DSPP3) must refuse capture without mutating an existing baseline.
  io.pccActive[3][2] = io.pccShadow[3][2] = 0x42;
  PanelPcc base;
  base.dspps = 0x3;
  base.dspp[0].enabled = true;
  base.dspp[0].words.w[0][0] = 0x7777;
  const PanelPcc sentinel = base;
  CHECK(!capturePanelPcc(io, path, base) && same(base, sentinel));
  io.pccActive[3][2] = io.pccShadow[3][2] = 0;

  // An active LM without a DSPP (LM4..LM7, e.g. 0x1f -> dspps 0xf != lms 0x1f) must be refused without mutating base.
  {
    model::Dpu partial = io;
    partial.regs[ctlReg(0, kCtlLayerActive)] = 0x1f;
    const LivePath partialPath = readPath(partial);
    CHECK(partialPath.ok && partialPath.lms == 0x1f && partialPath.dspps == 0xf);
    CHECK(!capturePanelPcc(partial, partialPath, base) && same(base, sentinel));
  }

  CHECK(capturePanelPcc(io, path, base));
  PanelPcc last = base;
  NightShift state;
  CHECK(state.setMatrix(kWarm) == NightShift::Input::accepted);
  const PanelPcc wanted = nightShiftPrograms(base, state);
  const uint32_t dither = 1u << 17;   // not this driver's: kept
  io.regs[ucscReg(0, 0, 0)] = dither;
  const NightShiftApply first = updateNightShift(io, path, wanted, last, false);
  CHECK(first.attempted && first.result.ok && first.result.dspps == 0xf && io.refused.empty());
  CHECK(first.pipes.flush == (1u << 0 | 1u << 1 | 1u << 2 | 1u << 18));
  CHECK(io.ucscActive[0][0][0] == (0x00300256u | dither));
  CHECK(ucscIs(io, {1, 2, 3}, kWarmWords) && std::memcmp(io.ucscActive[2][1], kWarmWords, sizeof kWarmWords) == 0);
  CHECK(io.storesTo(ucscReg(1, 1, 0)) == 0);   // no second rect there
  CHECK(io.firstStore(ucscReg(3, 0, 0), 0x00300256) > io.firstStore(ucscReg(3, 0, 10), 0x3c000000));   // the matrix before the enable
  for (unsigned d = 0; d < kDsppCount; ++d) CHECK(io.storesTo(ctlReg(0, kCtlDspp0Flush + 4 * d)) == 1);

  // The hidden cursor's pipes hold the words for the flush that shows it; the external output's pipes are left alone.
  for (unsigned p : kCursorPipes)
    for (unsigned k = 0; k < kUcscWords; ++k) CHECK(io.regs[ucscReg(p, 0, k)] == kWarmWords[k] && !io.ucscActive[p][0][k]);
  for (unsigned p = 4; p < 8; ++p) CHECK(io.storesTo(ucscReg(p, 0, 0)) == 0);
  io.regs[ctlReg(0, kCtlFetchActive)] = kQuadPipes | 1u << 4 | 1u << 5;   // shown
  CHECK(updateNightShift(io, path, wanted, last, true).result.ok && ucscIs(io, {8, 9}, kWarmWords));

  // Topology mismatch between two individually valid paths (0xf -> 0x3 via real readPath) writes nothing.
  {
    model::Dpu dual = io;
    dual.regs[ctlReg(0, kCtlLayerActive)] = 0x3;
    const LivePath dualPath = readPath(dual);
    CHECK(dualPath.ok && dualPath.lms == 0x3 && dualPath.dspps == 0x3);
    const size_t storesBefore = dual.stores.size();
    CHECK(!updateNightShift(dual, dualPath, wanted, last, true).attempted);
    CHECK(dual.stores.size() == storesBefore);
  }

  // A store that does not take, on the last DSPP or on the last pipe's control word, restores the previous state everywhere.
  state.setCorrection(kOne / 2);
  const PanelPcc dimmed = nightShiftPrograms(base, state);
  io.dropStore = pccReg(3, 0x30);
  io.dropValue = 0x4000;
  io.dropCount = 1;
  NightShiftApply fail = updateNightShift(io, path, dimmed, last, false);
  CHECK(fail.attempted && !fail.result.ok && fail.restored && same(last, wanted));
  for (unsigned d = 0; d < kDsppCount; ++d) CHECK(io.pccActive[d][0] == 0 && io.pccActive[d][4] == 0x1111u * (d + 1));
  io.dropStore = ucscReg(3, 0, 0);
  io.dropValue = 0;
  io.dropCount = 1;
  fail = updateNightShift(io, path, base, last, false);
  CHECK(!fail.result.ok && fail.restored && same(last, wanted) && ucscIs(io, {1, 2, 3, 8, 9}, kWarmWords));

  CHECK(updateNightShift(io, path, base, last, false).result.ok && same(last, base));
  CHECK(io.ucscActive[0][0][0] == dither);
  for (unsigned p : {1u, 2u, 3u, 8u, 9u}) CHECK(!io.ucscActive[p][0][0]);
  CHECK(!io.ucscActive[2][1][0]);

  // The flush waits for the pipes too.
  io.flushHeld = 1u << 18;   // VIG3
  const NightShiftApply stuck = updateNightShift(io, path, wanted, last, false);
  CHECK(!stuck.result.ok && !stuck.restored && std::strstr(stuck.result.why, "did not clear"));
}

static void testNightShiftColours()
{
  // OPD2413 location-9 matrices: True Tone at about 3360 K and part of its fade (#592), Night Shift half way and at its warmest.
  const uint64_t harmony[9] = {
    0xe93ec600, 0x135d7980, 0x0363c088,
    0xffffffffff1493b5, 0xd904d800, 0x0071a262,
    0xfffffffffe28adb0, 0xfffffffff94e0000, 0xb74e0000,
  };
  const uint64_t trueTone[9] = {s3132(.905), s3132(.083), s3132(.012), s3132(-.004), s3132(.835), s3132(.001),
                                s3132(-.006), s3132(-.022), s3132(.726)};   // issue #959
  const uint64_t nearUnity[9] = {
    0x00000000fe566f00, 0x00000000016be5d6, 0x00000000003dab7f,
    0xffffffffffeeb65d, 0x00000000fd248500, 0x000000000007db81,
    0xffffffffffded2e6, s3132(-0.002), s3132(0.980),
  };
  const uint64_t half[9] = {
    0xc5fa0000, 0x322c0000, 0x07dc0000,
    0xfffffffffd9a0000, 0x9b780000, 0x00ee0000,
    0xfffffffffbe00000, 0xfffffffff1860000, 0x54a60000,
  };
  const uint64_t warmest[9] = {
    0xa69c0000, 0x4fa80000, 0x09bc0000,
    0xfffffffffc2a0000, 0x61be0000, 0x00ce0000,
    0xfffffffffb600000, 0xfffffffff1840000, 0x22540000,
  };

  model::Dpu io;
  const LivePath path = readPath(io);
  PanelPcc base;
  CHECK(capturePanelPcc(io, path, base));
  PanelPcc last = base;
  NightShift state;
  const auto put = [&](const uint64_t (&raw)[9]) {
    CHECK(state.setMatrix(raw) == NightShift::Input::accepted);
    CHECK(updateNightShift(io, path, nightShiftPrograms(base, state), last, false).result.ok);
  };
  // Every colour of a 9-step cube, greys and primaries among them.
  for (const auto *raw : {&harmony, &trueTone, &nearUnity, &half, &warmest, &kUnity}) {
    put(*raw);
    double worst = 0;
    for (unsigned k = 0; k < 729; ++k) {
      const Rgb in{{k / 81 / 8.0, k / 9 % 9 / 8.0, k % 9 / 8.0}};
      const Rgb want = exact(*raw, in), got = shown(io, 1, in);
      for (unsigned o = 0; o < 3; ++o) worst = std::fmax(worst, std::fabs(got.c[o] - want.c[o]) * 255);
    }
    CHECK(worst < 0.5);
  }
  // The issue's table, in 8-bit codes.
  put(trueTone);
  const struct {
    Rgb in, want;
  } table[] = {
    {{{1, 1, 1}}, {{255, 235, 217}}}, {{{.5, .5, .5}}, {{127.5, 117.5, 108.5}}}, {{{1, 0, 0}}, {{244, 0, 0}}},
    {{{0, 1, 0}}, {{82, 235, 0}}},    {{{0, 0, 1}}, {{34, 11, 220}}},
  };
  for (const auto &row : table) {
    Rgb want = row.want;
    for (double &c : want.c) c /= 255;
    CHECK(near(shown(io, 0, row.in), want, 1));
  }
  // The correction scales the encoded picture, after the matrix.
  state.setCorrection(kOne / 2);
  CHECK(updateNightShift(io, path, nightShiftPrograms(base, state), last, false).result.ok);
  const Rgb full = exact(trueTone, {{1, 0, 0}});
  CHECK(near(shown(io, 0, {{1, 0, 0}}), {{full.c[0] / 2, full.c[1] / 2, full.c[2] / 2}}, 0.5));
}

int main()
{
  testDecode();
  testWords();
  testApply();
  testNightShift();
  testNightShiftQuadLm();
  testUcscWords();
  testNightShiftColours();
  if (failures) {
    std::printf("%d failures\n", failures);
    return 1;
  }
  std::printf("Sm8750Dpu PCC host tests: all passed\n");
  return 0;
}
