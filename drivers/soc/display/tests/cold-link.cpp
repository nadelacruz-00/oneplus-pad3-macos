// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host tests for DpuColdLink.h: the link image computed from the panel's 120 Hz mode equals the words the boot chain programs on
// this tablet (Sm8750Dpu's level-1 survey of a v0.3.0 boot: intf1/intf2 raw, dsi0/dsi1 raw, dsc0/dsc1 encoders; both links
// read the same), and the PLL words give back the bit clock that refreshes the panel at its mode's rate.
#include "DpuColdLink.h"

#include <cstdio>

using namespace sm8750dpu;
using namespace sm8750dpu::cold;

static unsigned gChecks, gFailures;
#define CHECK(cond)                                                                                              \
  do {                                                                                                           \
    ++gChecks;                                                                                                   \
    if (!(cond)) {                                                                                               \
      ++gFailures;                                                                                               \
      std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                                       \
    }                                                                                                            \
  } while (0)

constexpr uint64_t kStockBitHz = 1362553947;   // the stock device tree's qcom,mdss-dsi-panel-clockrate

static const Mode *modeAt(unsigned hz)
{
  for (const Mode &m : kModes)
    if (m.hz == hz) return &m;
  return nullptr;
}

static void boot120()
{
  const Mode *m = modeAt(120);
  CHECK(m != nullptr);
  if (!m) return;
  Image im{};
  CHECK(image(*m, &im));
  // The survey's words (intf1 raw, dsi0 raw, dsc0 enc0; the other link identical).
  const DsiWords dsi{0x02960060, 0x0a4800e8, 0x0a6102c7, 0x00200000, 0x00020000, im.dsi.compression};
  const IntfWords intf{0x02c80020, 0x001ce090, 0x00000590, 0x00028540, 0x001c983f, 0x02950060, 0x017a0060};
  const DscWords dsc{0x20120258, 2400u << 16 | 1696u, 20u << 16 | 848u};
  CHECK(differences(im, dsi, intf, dsc) == 0);
  CHECK(im.timing.htotal == 712 && im.timing.active == 566 && im.timing.vtotal == 2658 && im.timing.dataWidth == 283);
  // Every word is compared: a changed reading names its bit.
  IntfWords off = intf;
  off.dataHctl ^= 1;
  CHECK(differences(im, dsi, off, dsc) == 1u << 12);
  // VIDEO_COMPRESSION_MODE_CTRL: 1696 bytes in one packet, compressed pixel stream, one byte at the line's end, enabled.
  CHECK(im.dsi.compression == (1696u << 16 | 0x0bu << 8 | 1u << 4 | 1u));
}

static void rates120()
{
  const Mode *m = modeAt(120);
  if (!m) return;
  const Rates r = rates(*m);
  CHECK(r.modeKhz == 1175048);   // Linux csot_xn242_modes[0].clock
  // One link's pixel clock carries htotal 712 by vtotal 2658 at 120 Hz to within the kHz the mode's clock rounds off.
  const uint64_t ideal = uint64_t(712) * 2658 * 120;
  CHECK(r.pclkHz <= ideal && ideal - r.pclkHz < 1000);
  CHECK(r.byteHz * 4 == r.pclkHz * 3 && r.bitHz == r.byteHz * 8);
  Pll p{};
  CHECK(pll(r.bitHz, r.pclkHz, &p));
  CHECK(p.vcoHz == r.bitHz && p.decimal == 35);
  const uint64_t back = pllRate(p.decimal, p.fraction);
  CHECK(back <= r.bitHz && r.bitHz - back < kPllRefHz * 2 >> kPllFracBits);
  // DSI_PHY_7NM_QUIRK_V7_2 at 1.36 GHz: inverters 0x20 (1.3-2.5 GHz), VCO_CONFIG_1 0x08 (< 1.557 GHz), the PHY's <= 1.5 GHz set.
  CHECK(p.clockInverters == 0x20 && p.vcoConfig1 == 0x08 && p.analogFive1 == 0x01 && p.below1500);
  CHECK(p.outdivReg == 0 && p.bitDiv == 1 && p.pixDivBit == 6 && p.pixDivByTwo == 3);
}

static void allModes()
{
  // The boot loader starts kModes[0], and macOS prefers it.
  CHECK(kModes[0].hz == 120);
  for (const Mode &m : kModes) {
    Image im{};
    const bool built = image(m, &im);
    CHECK(built);
    if (!built) continue;
    // The INTF frame of the computed words refreshes at the mode's rate from the computed pixel clock (0.1 %).
    const uint64_t frame = uint64_t(im.intf.vsyncPeriod);
    const uint64_t milliHz = im.rate.pclkHz * 1000 / frame;
    CHECK(milliHz <= uint64_t(m.hz) * 1000 && uint64_t(m.hz) * 1000 - milliHz < uint64_t(m.hz));
    CHECK(im.intf.vsyncPeriod == im.timing.htotal * im.timing.vtotal);
    // On the one clock the link has, six bits a pixel and lane, every mode runs at its rate (90 Hz at 90.13).
    const double hz = kStockBitHz / 6.0 / double(frame);
    CHECK(hz > m.hz * 0.998 && hz < m.hz * 1.002);
    CHECK(im.dsi.total == ((im.timing.vtotal - 1) << 16 | (im.timing.htotal - 1)));
  }
}

static void pllLimits()
{
  Pll p{};
  CHECK(!pll(kPllMinHz - 1, 1, &p));
  CHECK(!pll(kPllMaxHz + 1, 1, &p));
  CHECK(!pll(1000000000, 0, &p));
  CHECK(!pll(1000000000, 1000000000 / 20, &p));   // a pixel divider past CLK_CFG0's four bits
  CHECK(v72ClockInverters(162999999) == 0xa0 && v72ClockInverters(4000000000) == 0x40 && v72ClockInverters(3999999999) == 0x00);
}

int main()
{
  boot120();
  rates120();
  allModes();
  pllLimits();
  std::printf("cold-link: %u checks, %u failures\n", gChecks, gFailures);
  return gFailures ? 1 : 0;
}
