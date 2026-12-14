// SPDX-License-Identifier: BSD-2-Clause-Patent
// Sm8750Dpu: the bonded DSI link's register image computed from the panel mode alone, the first part of rebuilding the display
// from power-off: the link rates, the DSI PHY PLL's divider words, the DSI hosts' video timing and compression word, the INTF
// timing engines and the DSC encoders' picture words. Portable, no store (tests/cold-link.cpp checks it against the words the
// boot chain programs on this tablet). The formulas are Linux msm's, read as the specification only:
//   dsi_host.c: dsi_adjust_pclk_for_compression, dsi_get_pclk_rate, dsi_byte_clk_get_rate (the rates), dsi_timing_setup (the
//     video timing, DSC branch), dsi_update_dsc_timing (VIDEO_COMPRESSION_MODE_CTRL);
//   phy/dsi_phy_7nm.c: dsi_pll_calc_dec_frac and dsi_pll_config_hzindep_reg for DSI_PHY_7NM_QUIRK_V7_2 (dsi_phy_3nm_8750_cfgs:
//     19.2 MHz reference, 18 fraction bits, 600 MHz..5 GHz); the clock tree of pll_7nm_register: byte = bit clock / 8, the
//     output and bit dividers at 1 when the VCO itself can run at the bit clock (clk_divider_bestdiv's exact first divider);
//   disp/dpu1/dpu_hw_intf.c: dpu_hw_intf_setup_timing_engine (DSC over a wide bus: data width = bytes per line / 6);
//   disp/dpu1/dpu_hw_dsc_1_2.c: dpu_hw_dsc_config_1_2 (MAIN_CONF, PICTURE_SIZE, SLICE_SIZE; split panel, two encoders a link).
// The DSC parameters are the panel's, from board.toml [display.panel] dsc (ErhaiDpuBoard.h: kDsc*, kSlice*); the panel's decoder
// is configured by its own on-commands, never by a DCS PPS.
#pragma once
#include <stdint.h>
#include "DpuHw.h"

namespace sm8750dpu {
namespace cold {

constexpr unsigned kLinks = 2, kLanes = 4, kRgbBpp = 24;   // Linux csot_xn242_desc: two bonded links of four lanes, RGB888
constexpr uint64_t kPllRefHz = 19200000, kPllMinHz = 600000000, kPllMaxHz = 5000000000;
constexpr unsigned kPllFracBits = 18;
constexpr uint32_t kDsiCompressedPixelStream = 0x0b;   // MIPI_DSI_COMPRESSED_PIXEL_STREAM

constexpr uint64_t multFrac(uint64_t x, uint64_t n, uint64_t d) { return x / d * n + x % d * n / d; }
constexpr unsigned divRoundUp(unsigned a, unsigned b) { return (a + b - 1) / b; }

// One link's horizontal timing in INTF/DSI pixel clocks: the porches halved, the active part the compressed line.
struct LinkTiming {
  unsigned active, hfp, hsync, hbp, htotal;   // per link, compressed active
  unsigned vactive, vfp, vsync, vbp, vtotal;
  unsigned bytesPerLine, dataWidth;           // the DSC bytes a line carries on one link; its wide-bus data width
};
inline LinkTiming linkTiming(const Mode &m)
{
  LinkTiming t{};
  t.bytesPerLine = kSlicesPerLink * kSliceWidth * kDscBpp / 8;
  t.active = divRoundUp(t.bytesPerLine * 8, kDscBpc * 3);   // dsi_timing_setup: bits per pclk on a wide bus in video mode
  t.hfp = m.hfp / kLinks;
  t.hsync = m.hsync / kLinks;
  t.hbp = m.hbp / kLinks;
  t.htotal = t.active + t.hfp + t.hsync + t.hbp;
  t.vactive = kPanelHeight;
  t.vfp = m.vfp;
  t.vsync = m.vsync;
  t.vbp = m.vbp;
  t.vtotal = modeVtotal(m);
  t.dataWidth = divRoundUp(t.bytesPerLine, 6);
  return t;
}

struct Rates {
  uint64_t modeKhz;   // drm_display_mode.clock of the panel's mode (kHz)
  uint64_t pclkHz;    // one link's pixel clock (compressed)
  uint64_t byteHz;    // one link's byte clock
  uint64_t bitHz;     // the lane bit clock = the master PLL's VCO
};
inline Rates rates(const Mode &m)
{
  Rates r{};
  const uint64_t htotal = modeHtotal(m), vtotal = modeVtotal(m);
  r.modeKhz = htotal * vtotal * m.hz / 1000;
  const uint64_t newHdisplay = uint64_t(divRoundUp(kPanelWidth / kLinks * kDscBpp, kDscBpc * 3)) * kLinks;
  r.pclkHz = multFrac(r.modeKhz * 1000, htotal - kPanelWidth + newHdisplay, htotal) / kLinks;
  r.byteHz = multFrac(r.pclkHz, kRgbBpp, 8 * kLanes);
  r.bitHz = r.byteHz * 8;
  return r;
}

// The master PHY's PLL for a VCO rate (the slave runs from it). Register words of dsi_pll_commit / config_hzindep_reg.
struct Pll {
  uint64_t vcoHz;
  uint32_t decimal, fraction;       // DECIMAL_DIV_START_1, FRAC_DIV_START_LOW/MID/HIGH_1 (18 bits)
  uint32_t clockInverters;          // CLOCK_INVERTERS_1
  uint32_t vcoConfig1;              // VCO_CONFIG_1
  uint32_t analogFive1;             // ANALOG_CONTROLS_FIVE_1
  bool below1500;                   // dsi_7nm_phy_enable: the PHY's <= 1.5 GHz choices (RESCODE 0x3c/0x38)
  uint32_t outdivReg, bitDiv;       // PLL_OUTDIV_RATE (log2 of the divider), CLK_CFG0[3:0]
  uint32_t pixDivBit, pixDivByTwo;  // CLK_CFG0[7:4] with DSICLK_SEL 0 (the bit clock) or 1 (half of it)
};
inline uint32_t v72ClockInverters(uint64_t f)
{
  static const struct { uint64_t below; uint32_t value; } kTable[] = {
      {163000000, 0xa0}, {175000000, 0x20}, {325000000, 0xa0}, {350000000, 0x20}, {650000000, 0xa0},
      {700000000, 0x20}, {1300000000, 0xa0}, {2500000000, 0x20}, {4000000000, 0x00}};
  for (const auto &e : kTable)
    if (f < e.below) return e.value;
  return 0x40;
}
// The VCO rate back from the words (dsi_pll_7nm_vco_recalc_rate).
constexpr uint64_t pllRate(uint32_t decimal, uint32_t fraction)
{
  return decimal * (kPllRefHz * 2) + (kPllRefHz * 2 * fraction >> kPllFracBits);
}
inline bool pll(uint64_t bitHz, uint64_t pclkHz, Pll *out)
{
  if (!out || bitHz < kPllMinHz || bitHz > kPllMaxHz || !pclkHz) return false;
  Pll p{};
  p.vcoHz = bitHz;
  const uint64_t q = (bitHz << kPllFracBits) / (kPllRefHz * 2);
  p.decimal = uint32_t(q >> kPllFracBits);
  p.fraction = uint32_t(q & ((1u << kPllFracBits) - 1));
  p.clockInverters = v72ClockInverters(bitHz);
  p.vcoConfig1 = bitHz < 1557000000 ? 0x08 : 0x01;
  p.analogFive1 = bitHz >= 3100000000 ? 0x03 : 0x01;
  p.below1500 = bitHz <= 1500000000;
  p.outdivReg = 0;
  p.bitDiv = 1;
  p.pixDivBit = uint32_t((bitHz + pclkHz / 2) / pclkHz);
  p.pixDivByTwo = uint32_t((bitHz / 2 + pclkHz / 2) / pclkHz);
  // The divider rounds to the nearest (the dsiclk divider has no SET_RATE_PARENT: the pixel clock is the bit clock's share).
  if (p.decimal > 0xff || !p.pixDivByTwo || p.pixDivBit > 15) return false;
  *out = p;
  return true;
}

// The words of one link (both links take the same, the bonded pair splitting the panel in halves).
struct DsiWords { uint32_t activeH, activeV, total, activeHsync, vsyncVpos, compression; };
struct IntfWords { uint32_t hsyncCtl, vsyncPeriod, vsyncWidth, dispVStart, dispVEnd, dispHctl, dataHctl; };
struct DscWords { uint32_t mainConf, picSize, sliceSize; };
struct Image {
  LinkTiming timing;
  Rates rate;
  Pll pll;
  DsiWords dsi;
  IntfWords intf;
  DscWords dsc;
};

inline bool image(const Mode &m, Image *out)
{
  if (!out) return false;
  Image im{};
  im.timing = linkTiming(m);
  im.rate = rates(m);
  if (!pll(im.rate.bitHz, im.rate.pclkHz, &im.pll)) return false;
  const LinkTiming &t = im.timing;
  // dsi_timing_setup: sync start 0; the active window after sync + back porch (full-mode numbers halved for the bonded pair).
  const unsigned haStart = t.hsync + t.hbp, haEnd = haStart + t.active, vaStart = t.vsync + t.vbp, vaEnd = vaStart + t.vactive;
  im.dsi.activeH = haEnd << 16 | haStart;
  im.dsi.activeV = vaEnd << 16 | vaStart;
  im.dsi.total = (t.vtotal - 1) << 16 | (t.htotal - 1);
  im.dsi.activeHsync = t.hsync << 16;
  im.dsi.vsyncVpos = t.vsync << 16;
  // dsi_update_dsc_timing, video, all slices in one packet: WC, DATATYPE, PKT_PER_LINE (log2 of 1), EOL_BYTE_NUM, EN.
  im.dsi.compression = t.bytesPerLine << 16 | kDsiCompressedPixelStream << 8 | (t.bytesPerLine % 3) << 4 | 1u;
  // dpu_hw_intf_setup_timing_engine, no skew, no border.
  const uint32_t hp = t.htotal, start = t.hsync + t.hbp;
  im.intf.hsyncCtl = hp << 16 | t.hsync;
  im.intf.vsyncPeriod = t.vtotal * hp;
  im.intf.vsyncWidth = t.vsync * hp;
  im.intf.dispVStart = (t.vsync + t.vbp) * hp;
  im.intf.dispVEnd = (t.vtotal - t.vfp) * hp - 1;
  im.intf.dispHctl = (hp - t.hfp - 1) << 16 | start;
  im.intf.dataHctl = (start + t.dataWidth - 1) << 16 | start;
  // dpu_hw_dsc_config_1_2: minor version, bpp in 1/16 at bit 10, block prediction (20), RGB conversion (4), line buffer depth
  // bpc + 1 (drm_dsc_setup_rc_params' line_buf_depth for 8 bpc DSC 1.2), bpc; the picture is one link's.
  im.dsc.mainConf = kDscMinor << 28 | (kDscBpp << 4) << 10 | uint32_t(kDscBlockPrediction) << 20 | 1u << 4 | (kDscBpc + 1) << 6 |
                    kDscBpc;
  im.dsc.picSize = kPanelHeight << 16 | kPanelWidth / kLinks;
  im.dsc.sliceSize = kSliceHeight << 16 | kSliceWidth;
  *out = im;
  return true;
}

// Which computed words differ from what a running link holds (the survey's reading): bit n set = word n differs, in the order
// DSI activeH, activeV, total, activeHsync, vsyncVpos, compression, INTF hsyncCtl, vsyncPeriod, vsyncWidth, dispVStart,
// dispVEnd, dispHctl, dataHctl, DSC mainConf, picSize, sliceSize.
constexpr unsigned kWords = 16;
inline uint32_t differences(const Image &im, const DsiWords &dsi, const IntfWords &intf, const DscWords &dsc)
{
  const uint32_t want[kWords] = {im.dsi.activeH, im.dsi.activeV, im.dsi.total, im.dsi.activeHsync, im.dsi.vsyncVpos,
                                 im.dsi.compression, im.intf.hsyncCtl, im.intf.vsyncPeriod, im.intf.vsyncWidth, im.intf.dispVStart,
                                 im.intf.dispVEnd, im.intf.dispHctl, im.intf.dataHctl, im.dsc.mainConf, im.dsc.picSize,
                                 im.dsc.sliceSize};
  const uint32_t have[kWords] = {dsi.activeH, dsi.activeV, dsi.total, dsi.activeHsync, dsi.vsyncVpos, dsi.compression,
                                 intf.hsyncCtl, intf.vsyncPeriod, intf.vsyncWidth, intf.dispVStart, intf.dispVEnd, intf.dispHctl,
                                 intf.dataHctl, dsc.mainConf, dsc.picSize, dsc.sliceSize};
  uint32_t mask = 0;
  for (unsigned i = 0; i < kWords; ++i)
    if (want[i] != have[i]) mask |= 1u << i;
  return mask;
}

}  // namespace cold
}  // namespace sm8750dpu
