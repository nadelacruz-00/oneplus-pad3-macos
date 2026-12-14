// SPDX-License-Identifier: BSD-2-Clause-Patent
// Origin: https://github.com/lenzhang/UniXNU-xiaomipad8pro commit 3365412ecd7bfe63fd7a7c83e309a25c8bec6119
// The Bluetooth UART's own part of the GENI serial engine (QUP2 SE6) over drivers/common/geni/GeniSerial.h: Sm8750Bluetooth's level 1
// survey (loads only, behind its gates) and the SE6 RCG plan, as pure functions the host tests check. From the behaviour of Linux
// qcom_geni_serial.c, qcom-geni-se.c and geni-se.h, read as the specification only.
//
// Level 1's rules:
//   always       GCC (the QUP2 vote word, the five branch CBCRs, the SE6 RCG and its DFS table) and TLMM (the UART's four pins,
//                WLAN_EN): always-on blocks
//   SE clocked   (the five branches running) the wrapper's version word and SE6's registers, except the FIFO windows: a load of the RX FIFO pops a
//                word, so 0x700..0x7ff is never loaded by anything in this file
//   SMMU         the stream-match groups and stream-to-context words of stream 0x423, and the bank of a translating match
// A load from an unclocked block can stall the bus: every gated load happens after its gate read true in the same pass.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include "BtHw.h"
#include "../../common/geni/GeniSerial.h"

namespace sm8750bt {

using namespace geni;

inline const char *protocolName(uint32_t p)
{
  switch (p) {
  case 0: return "none";
  case 1: return "SPI";
  case 2: return "UART";
  case 3: return "I2C";
  case 4: return "I3C";
  case 5: return "SPI slave";
  case 0xff: return "invalid (no firmware)";
  default: return "?";
  }
}

// An RCG's output from CFG, M and the N register (~(N - M)), for parent map 5 (BtHw.h): 0 when the source is unknown or M/N is
// degenerate (clk-rcg2's calc_rate: rate * 2 / (hid + 1), then * M / N in M/N mode).
inline uint32_t rcgRate(uint32_t cfg, uint32_t m, uint32_t nRegister)
{
  uint64_t hz = kRcgParentHz[(cfg >> 8) & 7u];
  const uint32_t hid = cfg & 0x1fu, mode = (cfg >> 12) & 3u;
  if (!hz) return 0;
  if (hid) hz = hz * 2 / (hid + 1);
  if (mode) {
    const uint32_t mm = m & 0xffffu, n = ((~nRegister) & 0xffffu) + mm;
    if (!mm || !n || mm > n) return 0;
    hz = hz * mm / n;
  }
  return uint32_t(hz);
}

// ----------------------------------------------------------------------------------------------------------- the survey
struct Clocks {
  uint32_t vote = 0;
  uint32_t cbcr[kBranchCount] = {};
  bool on[kBranchCount] = {};
  uint32_t rcgCmd = 0, rcgCfg = 0, rcgM = 0, rcgN = 0, rcgD = 0, rcgHz = 0;
  uint32_t dfsCmd = 0, dfsCfg[kRcgDfsLevels] = {}, dfsM[kRcgDfsLevels] = {}, dfsN[kRcgDfsLevels] = {}, dfsHz[kRcgDfsLevels] = {};
  bool dfs = false;
  unsigned dfsLevel = 0;
  bool seOn = false;   // all five branches running: SE6's and the wrapper's registers may be loaded
};
// A branch runs when its CLK_OFF bit is clear; with `hwcg`, an AHB branch under hardware gating (HW_CTL) whose vote bit is set
// counts as running too (Sm8750Wifi's sm8750-wifi-hwcg rule: off by default).
inline bool branchRuns(const Branch &b, uint32_t cbcr, uint32_t vote, bool hwcg)
{
  if (!(cbcr & kCbcrClkOff)) return true;
  return hwcg && b.hwcg && (cbcr & kCbcrHwCtl) && (vote & b.vote);
}
template <class Load> Clocks surveyClocks(Load &&load, bool hwcg)
{
  Clocks c;
  c.vote = load(kGcc + kGccQup2Vote);
  c.seOn = true;
  for (unsigned i = 0; i < kBranchCount; ++i) {
    c.cbcr[i] = load(kGcc + kBranches[i].cbcr);
    c.on[i] = branchRuns(kBranches[i], c.cbcr[i], c.vote, hwcg);
    c.seOn = c.seOn && c.on[i];
  }
  const uint64_t r = kGcc + kGccS6Rcg;
  c.rcgCmd = load(r);
  c.rcgCfg = load(r + kRcgCfg);
  c.rcgM = load(r + kRcgM);
  c.rcgN = load(r + kRcgN);
  c.rcgD = load(r + kRcgD);
  c.rcgHz = rcgRate(c.rcgCfg, c.rcgM, c.rcgN);
  c.dfsCmd = load(r + kRcgDfsCmd);
  c.dfs = (c.dfsCmd & 1u) != 0;
  c.dfsLevel = (c.dfsCmd >> 1) & 0xfu;
  if (c.dfs) {
    for (unsigned l = 0; l < kRcgDfsLevels; ++l) {
      c.dfsCfg[l] = load(r + kRcgDfsPerf + 4 * l);
      c.dfsM[l] = load(r + kRcgDfsM + 4 * l);
      c.dfsN[l] = load(r + kRcgDfsN + 4 * l);
      c.dfsHz[l] = rcgRate(c.dfsCfg[l], c.dfsM[l], c.dfsN[l]);
    }
  }
  return c;
}
// The rates the SE's clock select can choose from: the DFS levels when DFS is on, else the RCG's frequency table (GCC).
inline unsigned clockLevels(const Clocks &c, uint32_t *rates, unsigned cap)
{
  unsigned n = 0;
  if (c.dfs) {
    for (unsigned l = 0; l < kRcgDfsLevels && n < cap; ++l)
      if (c.dfsHz[l]) rates[n++] = c.dfsHz[l];
  } else {
    for (unsigned i = 0; i < kS6RateCount && n < cap; ++i) rates[n++] = kS6Rates[i];
  }
  return n;
}

struct PinWords {
  uint32_t cfg = 0, io = 0;
};
struct PinDecode {
  unsigned pull, function, driveMa;
  bool outputEnable, in, out;
};
inline PinDecode decodePin(uint32_t cfg, uint32_t io)
{
  PinDecode d;
  d.pull = cfg & 3u;
  d.function = (cfg >> 2) & 0xfu;
  d.driveMa = (((cfg >> 6) & 7u) + 1) * 2;
  d.outputEnable = (cfg >> 9) & 1u;
  d.in = io & 1u;
  d.out = (io >> 1) & 1u;
  return d;
}
inline const char *pullName(unsigned pull) { return pull == 0 ? "none" : pull == 1 ? "down" : pull == 2 ? "keeper" : "up"; }
// What the DT's state asks for (BtHw.h kPins): the function, and the pull it names.
inline bool pinAsDt(const Pin &p, const PinDecode &d)
{
  const unsigned pull = p.pull < 0 ? 1u : p.pull > 0 ? 3u : 0u;
  return d.function == p.function && (p.function == 0 || d.pull == pull);
}
struct Pins {
  PinWords pin[kPinCount];
};
template <class Load> Pins surveyPins(Load &&load)
{
  Pins p;
  for (unsigned i = 0; i < kPinCount; ++i) p.pin[i] = {load(tlmmCfg(kPins[i].gpio)), load(tlmmIo(kPins[i].gpio))};
  return p;
}

// SE6 and the wrapper's version: loaded only when Clocks::seOn. Never the FIFO windows.
struct Se {
  bool read = false;
  uint32_t qupVersion = 0;
  uint32_t forceDefault = 0, outputCtrl = 0, cgc = 0, status = 0, mClk = 0, sClk = 0, ifDisable = 0, fwRevision = 0, clkSel = 0;
  uint32_t loopback = 0, ioMacro = 0, txTrans = 0, txWordLen = 0, txStopBits = 0, txTransLen = 0, rxTrans = 0, rxWordLen = 0,
           rxStale = 0, txParity = 0, rxParity = 0, manualRfr = 0;
  uint32_t byteGran = 0, dmaMode = 0, txPack0 = 0, txPack1 = 0, rxPack0 = 0, rxPack1 = 0;
  uint32_t mCmd0 = 0, mIrqStatus = 0, mIrqEn = 0, sCmd0 = 0, sIrqStatus = 0, sIrqEn = 0;
  uint32_t txFifoStatus = 0, rxFifoStatus = 0, txWm = 0, rxWm = 0, rxRfrWm = 0, ios = 0, mGpLength = 0, sGpLength = 0;
  uint32_t dmaTxIrq = 0, dmaRxIrq = 0, dmaRxLenIn = 0, gsiEventEn = 0, seIrqEn = 0, hwParam0 = 0, hwParam1 = 0, dmaGeneral = 0;
};
// The SE offsets level 1 loads, in one place, so the host test can check that none of them is in a FIFO window.
constexpr uint32_t kSeSurveyOffsets[] = {
  kForceDefault, kOutputCtrl, kCgcCtrl, kGeniStatus, kSerMClkCfg, kSerSClkCfg, kIfDisable, kFwRevision, kClkSel, kUartLoopback,
  kUartIoMacro, kUartTxTransCfg, kUartTxWordLen, kUartTxStopBits, kUartTxTransLen, kUartRxTransCfg, kUartRxWordLen, kUartRxStale,
  kUartTxParity, kUartRxParity, kUartManualRfr, kByteGran, kDmaModeEn, kTxPack0, kTxPack1, kRxPack0, kRxPack1, kMCmd0, kMIrqStatus,
  kMIrqEn, kSCmd0, kSIrqStatus, kSIrqEn, kTxFifoStatus, kRxFifoStatus, kTxWatermark, kRxWatermark, kRxRfrWatermark, kGeniIos,
  kMGpLength, kSGpLength, kDmaTxIrqStat, kDmaRxIrqStat, kDmaRxLenIn, kGsiEventEn, kSeIrqEn, kHwParam0, kHwParam1, kDmaGeneralCfg};
constexpr bool inFifoWindow(uint32_t off) { return off >= kTxFifo && off < kTxFifoStatus; }
template <class Load> Se surveySe(const Clocks &c, bool wanted, Load &&load)
{
  Se s;
  if (!c.seOn || !wanted) return s;
  s.read = true;
  s.qupVersion = load(kQup2 + kQupHwVersion);
  const auto r = [&](uint32_t off) { return inFifoWindow(off) ? 0u : load(kSe6 + off); };
  s.forceDefault = r(kForceDefault);
  s.outputCtrl = r(kOutputCtrl);
  s.cgc = r(kCgcCtrl);
  s.status = r(kGeniStatus);
  s.mClk = r(kSerMClkCfg);
  s.sClk = r(kSerSClkCfg);
  s.ifDisable = r(kIfDisable);
  s.fwRevision = r(kFwRevision);
  s.clkSel = r(kClkSel);
  s.loopback = r(kUartLoopback);
  s.ioMacro = r(kUartIoMacro);
  s.txTrans = r(kUartTxTransCfg);
  s.txWordLen = r(kUartTxWordLen);
  s.txStopBits = r(kUartTxStopBits);
  s.txTransLen = r(kUartTxTransLen);
  s.rxTrans = r(kUartRxTransCfg);
  s.rxWordLen = r(kUartRxWordLen);
  s.rxStale = r(kUartRxStale);
  s.txParity = r(kUartTxParity);
  s.rxParity = r(kUartRxParity);
  s.manualRfr = r(kUartManualRfr);
  s.byteGran = r(kByteGran);
  s.dmaMode = r(kDmaModeEn);
  s.txPack0 = r(kTxPack0);
  s.txPack1 = r(kTxPack1);
  s.rxPack0 = r(kRxPack0);
  s.rxPack1 = r(kRxPack1);
  s.mCmd0 = r(kMCmd0);
  s.mIrqStatus = r(kMIrqStatus);
  s.mIrqEn = r(kMIrqEn);
  s.sCmd0 = r(kSCmd0);
  s.sIrqStatus = r(kSIrqStatus);
  s.sIrqEn = r(kSIrqEn);
  s.txFifoStatus = r(kTxFifoStatus);
  s.rxFifoStatus = r(kRxFifoStatus);
  s.txWm = r(kTxWatermark);
  s.rxWm = r(kRxWatermark);
  s.rxRfrWm = r(kRxRfrWatermark);
  s.ios = r(kGeniIos);
  s.mGpLength = r(kMGpLength);
  s.sGpLength = r(kSGpLength);
  s.dmaTxIrq = r(kDmaTxIrqStat);
  s.dmaRxIrq = r(kDmaRxIrqStat);
  s.dmaRxLenIn = r(kDmaRxLenIn);
  s.gsiEventEn = r(kGsiEventEn);
  s.seIrqEn = r(kSeIrqEn);
  s.hwParam0 = r(kHwParam0);
  s.hwParam1 = r(kHwParam1);
  s.dmaGeneral = r(kDmaGeneralCfg);
  return s;
}
// The baud rate the SE's serial clock gives (0: not derivable), from the source rate the clock select points at.
inline uint32_t seBaud(const Se &s, uint32_t sourceHz)
{
  const SerClk k = decodeSerClk(s.mClk);
  if (!k.enabled || !k.divider || !sourceHz) return 0;
  return sourceHz / k.divider / sampling(s.qupVersion);
}

// The apps SMMU's entries for one stream (ARM SMMUv2: SMR valid bit 31, mask 30:16, id 14:0; S2CR type 17:16 (0 translate through
// context bank 7:0, 1 bypass, 2 fault)), and the bank's SCTLR when it translates. Read only; re-expressed from Sm8750Wifi's
// surveySmmu (same repository).
struct SmmuMatch {
  unsigned group = 0;
  uint32_t smr = 0, s2cr = 0, sctlr = 0;
};
struct SmmuStream {
  uint32_t idr0 = 0, idr1 = 0, groups = 0, banks = 0, pages = 0;
  const char *error = nullptr;
  SmmuMatch found[4];
  unsigned count = 0;
};
template <class Read> SmmuStream surveySmmu(uint16_t stream, Read &&rd)
{
  SmmuStream s;
  s.idr0 = rd(0x20);
  s.idr1 = rd(0x24);
  s.groups = s.idr0 & 0xffu;
  if (s.groups > 128) s.groups = 128;
  s.banks = s.idr1 & 0xffu;
  s.pages = 1u << (((s.idr1 >> 28) & 7u) + 1);
  if ((s.idr1 >> 31) || !s.groups || !s.banks || s.banks > 128 || uint64_t(s.pages + s.banks) * 4096 > kSmmuBytes) {
    s.error = "unsupported SMMU geometry";
    return s;
  }
  for (unsigned g = 0; g < s.groups && s.count < 4; ++g) {
    const uint32_t smr = rd(0x800 + 4 * g);
    if (!(smr & 0x80000000u)) continue;
    const uint32_t mask = (smr >> 16) & 0x7fffu;
    if (((smr ^ stream) & 0x7fffu & ~mask) != 0) continue;
    SmmuMatch &m = s.found[s.count++];
    m.group = g;
    m.smr = smr;
    m.s2cr = rd(0xc00 + 4 * g);
    if (((m.s2cr >> 16) & 3u) == 0 && (m.s2cr & 0xffu) < s.banks) m.sctlr = rd((s.pages + (m.s2cr & 0xffu)) * 4096);
  }
  return s;
}

// ------------------------------------------------------------------------------------- the later levels' plans (pure, not applied)
// The serial clock for a baud rate: Linux's choice (geni_serial_set_rate + geni_se_clk_freq_match, inexact allowed): for each
// source rate the divider rounds up, the rate it gives is never above the one asked for, the closest wins and an exact one ends
// the search. `levels` are the rates the clock select can choose (clockLevels).
// The SE6 RCG's registers for one entry of its table (DFS off): CFG keeps the bits clk-rcg2 does not own; M, N and D are 16-bit
// fields (their upper bits kept); `mnd` false: the entry has no M/N and those three are not written. The writes go M, N, D, CFG, then
// CMD's update bit (level 3, BtBringup.h).
struct RcgPlan {
  bool ok = false, mnd = false;
  unsigned index = 0;
  uint32_t hz = 0, cfg = 0, m = 0, n = 0, d = 0;
};
inline RcgPlan planRcg(uint32_t hz, uint32_t cfgNow, uint32_t mNow, uint32_t nNow, uint32_t dNow)
{
  RcgPlan p;
  for (unsigned i = 0; i < kS6RateCount; ++i) {
    const RcgEntry &e = kS6Table[i];
    if (e.hz != hz) continue;
    p.ok = true;
    p.index = i;
    p.hz = hz;
    p.mnd = e.n != 0;
    p.cfg = (cfgNow & ~kRcgCfgMask) | uint32_t(e.source) << 8 | e.halfDivider | (p.mnd && e.m != e.n ? 2u << 12 : 0u);
    if (p.mnd) {
      const uint32_t twoD = e.n < e.m ? e.m : e.n > 2u * (e.n - e.m) ? 2u * (e.n - e.m) : e.n;   // clamp(N, M, 2 (N - M))
      p.m = (mNow & ~0xffffu) | e.m;
      p.n = (nNow & ~0xffffu) | (~uint32_t(e.n - e.m) & 0xffffu);
      p.d = (dNow & ~0xffffu) | (~twoD & 0xffffu);
    }
    return p;
  }
  return p;
}
}  // namespace sm8750bt
