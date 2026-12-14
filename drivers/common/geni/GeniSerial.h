// SPDX-License-Identifier: BSD-2-Clause-Patent
// Origin: https://github.com/lenzhang/UniXNU-xiaomipad8pro commit 3365412ecd7bfe63fd7a7c83e309a25c8bec6119
// The GENI serial engine as a UART: register offsets and bits, decoders, and the clock, packing and set-up plans as pure functions.
// Register facts from Linux qcom_geni_serial.c, qcom-geni-se.c and geni-se.h, read as the specification only.
#pragma once
#include <stdint.h>
#include <stddef.h>

namespace geni {
constexpr uint32_t kForceDefault = 0x20, kOutputCtrl = 0x24, kCgcCtrl = 0x28, kGeniStatus = 0x40, kSerMClkCfg = 0x48,
                   kSerSClkCfg = 0x4c, kIfDisable = 0x64, kFwRevision = 0x68, kClkSel = 0x7c, kByteGran = 0x254,
                   kDmaModeEn = 0x258, kTxPack0 = 0x260, kTxPack1 = 0x264, kRxPack0 = 0x284, kRxPack1 = 0x288, kMCmd0 = 0x600,
                   kMCmdCtrl = 0x604, kMIrqStatus = 0x610, kMIrqEn = 0x614, kMIrqClear = 0x618, kSCmd0 = 0x630,
                   kSCmdCtrl = 0x634, kSIrqStatus = 0x640, kSIrqEn = 0x644, kSIrqClear = 0x648, kTxFifo = 0x700, kRxFifo = 0x780,
                   kTxFifoStatus = 0x800, kRxFifoStatus = 0x804, kTxWatermark = 0x80c, kRxWatermark = 0x810,
                   kRxRfrWatermark = 0x814, kGeniIos = 0x908, kMGpLength = 0x910, kSGpLength = 0x914, kDmaTxIrqStat = 0xc40,
                   kDmaTxIrqClr = 0xc44, kDmaRxIrqStat = 0xd40, kDmaRxIrqClr = 0xd44, kDmaRxLenIn = 0xd54, kGsiEventEn = 0xe18,
                   kSeIrqEn = 0xe1c, kHwParam0 = 0xe24, kHwParam1 = 0xe28, kDmaGeneralCfg = 0xe30;
// The UART's own (qcom_geni_serial.c).
constexpr uint32_t kUartLoopback = 0x22c, kUartIoMacro = 0x240, kUartTxTransCfg = 0x25c, kUartTxWordLen = 0x268,
                   kUartTxStopBits = 0x26c, kUartTxTransLen = 0x270, kUartRxTransCfg = 0x280, kUartRxWordLen = 0x28c,
                   kUartRxStale = 0x294, kUartTxParity = 0x2a4, kUartRxParity = 0x2a8, kUartManualRfr = 0x2ac;
// Fields.
constexpr uint32_t kMCmdActive = 1u << 0, kSCmdActive = 1u << 12;             // SE_GENI_STATUS
constexpr uint32_t kSerClkEnable = 1u << 0, kClkDivShift = 4, kClkDivMax = 0xfff;   // GENI_SER_{M,S}_CLK_CFG, 15:4 the divider
constexpr uint32_t kFifoIfDisable = 1u << 0;                                   // GENI_IF_DISABLE_RO: FIFO interface off (GSI only)
constexpr uint32_t kDmaModeOn = 1u << 0;                                       // SE_GENI_DMA_MODE_EN: SE DMA instead of FIFO
constexpr uint32_t kUartTxParityEn = 1u << 0, kUartCtsMask = 1u << 1;          // SE_UART_TX_TRANS_CFG (CTS mask: ignore CTS)
constexpr uint32_t kUartRxParityEn = 1u << 4;                                  // SE_UART_RX_TRANS_CFG
constexpr uint32_t kParityCalc = 1u << 0;                                      // SE_UART_{TX,RX}_PARITY_CFG
constexpr uint32_t kRfrManual = 1u << 31, kRfrNotReady = 1u << 1, kRfrReady = 1u << 0;   // SE_UART_MANUAL_RFR
constexpr uint32_t kLoopRxTx = 1u << 0, kLoopCtsRts = 1u << 1;                 // SE_UART_LOOPBACK_CFG
constexpr uint32_t kIosRx = 1u << 0, kIosCts = 1u << 1;                        // SE_GENI_IOS: RX line level, CTS (low = asserted)
constexpr uint32_t kOpcodeShift = 27, kUartStartTx = 1, kUartStartRead = 1;    // M/S_CMD0: opcode 31:27, parameters 26:0
constexpr uint32_t kMCmdDone = 1u << 0, kMTxFifoWatermark = 1u << 30;          // M_IRQ_STATUS
constexpr uint32_t kSRxFifoWatermark = 1u << 26, kSRxFifoLast = 1u << 27;      // S_IRQ_STATUS
constexpr uint32_t kCmdAbort = 1u << 1, kCmdCancel = 1u << 2;                  // M/S_CMD_CTRL
constexpr uint32_t kIrqCmdCancel = 1u << 4, kIrqCmdAbort = 1u << 5;            // M/S_IRQ_STATUS: the cancel / abort finished
constexpr uint32_t kRxLast = 1u << 31, kRxLastValidShift = 28, kRxWordsMask = 0x1ffffff;   // RX_FIFO_STATUS
constexpr uint32_t kTxWordsMask = 0x0fffffff;                                  // TX_FIFO_STATUS
// geni-se.h's common interrupt enables (what geni_se_init ORs in), and the CGC / output defaults of geni_se_io_init.
constexpr uint32_t kMCommonIrqs = 0x7eu | (1u << 22) | (1u << 23) | (1u << 24) | (1u << 25) | (1u << 28) | (1u << 29);
constexpr uint32_t kSCommonIrqs = 0x3eu | 0x3e00u | (1u << 24) | (1u << 25);
constexpr uint32_t kDefaultCgc = 0x7f, kDefaultOutputCtrl = 0x7f, kDmaCgcOn = 0xf, kSeIrqGeni = (1u << 2) | (1u << 3);
// The QUP version from which the UART samples 16 times a bit instead of 32 (QUP_SE_VERSION_2_5).
constexpr uint32_t kQupVersion25 = 0x20050000;
constexpr uint32_t kProtoUart = 2;

struct FwRevision {
  uint32_t protocol, version;
};
inline FwRevision decodeFwRevision(uint32_t v) { return {(v >> 8) & 0xffu, v & 0xffu}; }
inline uint32_t qupMajor(uint32_t v) { return v >> 28; }
inline uint32_t qupMinor(uint32_t v) { return (v >> 16) & 0xfffu; }
// SE_HW_PARAM_0 / _1: FIFO width 29:24 (bits), depth 21:16 in words, 23:16 from QUP 3.10 on (geni-se.h's two masks).
struct Fifo {
  uint32_t depth, widthBits;
};
inline Fifo decodeFifo(uint32_t hwParam, uint32_t qupVersion)
{
  const bool wide = (qupMajor(qupVersion) == 3 && qupMinor(qupVersion) >= 10) || qupMajor(qupVersion) > 3;
  return {(hwParam >> 16) & (wide ? 0xffu : 0x3fu), (hwParam >> 24) & 0x3fu};
}
struct SerClk {
  bool enabled;
  uint32_t divider;
};
inline SerClk decodeSerClk(uint32_t v) { return {(v & kSerClkEnable) != 0, (v >> kClkDivShift) & kClkDivMax}; }
inline unsigned sampling(uint32_t qupVersion) { return qupVersion >= kQupVersion25 ? 16u : 32u; }
struct ClockPlan {
  bool ok = false;
  const char *why = nullptr;
  unsigned sampling = 0, level = 0;
  uint32_t sourceHz = 0, divider = 0, serClkCfg = 0, baud = 0;
  int32_t errorPpm = 0;
};
inline ClockPlan planClock(uint32_t baud, uint32_t qupVersion, const uint32_t *levels, unsigned count)
{
  ClockPlan p;
  p.sampling = sampling(qupVersion);
  if (!baud || !count) {
    p.why = "no baud rate or no source rate";
    return p;
  }
  const uint64_t want = uint64_t(baud) * p.sampling;
  uint64_t best = ~0ull;
  for (unsigned i = 0; i < count; ++i) {
    if (!levels[i]) continue;
    const uint64_t div = (levels[i] + want - 1) / want;
    const uint64_t delta = want - levels[i] / div;
    if (delta < best) {
      best = delta;
      p.level = i;
      p.sourceHz = levels[i];
      p.divider = uint32_t(div);
      if (!delta) break;
    }
  }
  if (best == ~0ull) {
    p.why = "no usable source rate";
    return p;
  }
  if (p.divider > kClkDivMax) {
    p.why = "the divider does not fit in 12 bits";
    return p;
  }
  p.serClkCfg = kSerClkEnable | p.divider << kClkDivShift;
  p.baud = uint32_t(p.sourceHz / p.divider / p.sampling);
  p.errorPpm = int32_t((int64_t(p.baud) - int64_t(baud)) * 1000000 / int64_t(baud));
  p.ok = true;
  return p;
}

// The FIFO packing vectors for 8-bit words, four to a FIFO word, least significant byte first (what qcom_geni_serial asks
// geni_se_config_packing for): four vectors of (start bit 9:5, direction 4, length - 1 3:1, stop 0), two to a register.
struct Packing {
  uint32_t cfg0, cfg1, byteGran;
};
inline Packing uartPacking()
{
  uint32_t v[4];
  for (unsigned i = 0; i < 4; ++i) v[i] = (8u * i) << 5 | 7u << 1;
  v[3] |= 1u;
  return {v[0] | v[1] << 10, v[2] | v[3] << 10, 0};
}

// The UART set-up of level 3, as a list of writes (offset, value, what) in Linux's order: port set-up (stale count, packing,
// geni_se_init with interrupts off for polling, FIFO mode), then the line settings (serial clock, 8N1, flow control, loopback).
struct Write {
  uint32_t offset, value;
  const char *what;
};
struct UartOptions {
  uint32_t baud = 0;
  bool hwFlow = false;        // CTS honoured, RFR driven by the engine (both sides of the link use RTS/CTS)
  bool loopback = false;     // TX to RX and RTS to CTS inside the engine: the level 3 self test before BT_EN rises
  bool interrupts = false;   // SE_IRQ_EN's GENI M/S outputs (polled: off; the status registers still latch)
};
struct UartPlan {
  bool ok = false;
  const char *why = nullptr;
  ClockPlan clock;
  Write writes[40];
  unsigned count = 0;
  bool overflow = false;
};
inline UartPlan planUart(const UartOptions &o, uint32_t qupVersion, uint32_t rxFifoDepth, const uint32_t *levels, unsigned levelCount)
{
  UartPlan p;
  p.clock = planClock(o.baud, qupVersion, levels, levelCount);
  if (!p.clock.ok) {
    p.why = p.clock.why;
    return p;
  }
  if (rxFifoDepth < 4) {
    p.why = "the RX FIFO depth is not plausible";
    return p;
  }
  const Packing k = uartPacking();
  auto add = [&](uint32_t off, uint32_t value, const char *what) {
    if (p.count < sizeof p.writes / sizeof p.writes[0]) p.writes[p.count++] = {off, value, what};
    else p.overflow = true;
  };
  add(kUartRxStale, 10 * 16, "RX stale count: 16 characters of 10 bits");
  add(kTxPack0, k.cfg0, "TX packing 0");
  add(kTxPack1, k.cfg1, "TX packing 1");
  add(kRxPack0, k.cfg0, "RX packing 0");
  add(kRxPack1, k.cfg1, "RX packing 1");
  add(kByteGran, k.byteGran, "byte granularity: four 8-bit words a FIFO word");
  add(kGsiEventEn, 0, "no GSI events");
  add(kMIrqClear, 0xffffffffu, "clear the main sequencer's status");
  add(kSIrqClear, 0xffffffffu, "clear the secondary sequencer's status");
  add(kDmaTxIrqClr, 0xffffffffu, "clear the TX DMA status");
  add(kDmaRxIrqClr, 0xffffffffu, "clear the RX DMA status");
  add(kCgcCtrl, kDefaultCgc, "clock gating: the default enables (ORed in)");
  add(kDmaGeneralCfg, kDmaCgcOn, "DMA clock gating on (ORed in)");
  add(kOutputCtrl, kDefaultOutputCtrl, "drive the IO outputs");
  add(kForceDefault, 1, "force the IO defaults");
  add(kSeIrqEn, o.interrupts ? kSeIrqGeni : 0u, o.interrupts ? "GENI M/S interrupt outputs on" : "interrupt outputs off (polled)");
  add(kDmaModeEn, 0, "FIFO mode");
  add(kRxWatermark, 2, "RX watermark");
  add(kRxRfrWatermark, rxFifoDepth - 2, "RFR deasserted two words before the RX FIFO is full");
  add(kMIrqEn, kMCommonIrqs | kMCmdDone, "main sequencer status bits (latched, polled)");
  add(kSIrqEn, kSCommonIrqs | kSRxFifoWatermark | kSRxFifoLast, "secondary sequencer status bits (latched, polled)");
  add(kSerMClkCfg, p.clock.serClkCfg, "serial clock (main)");
  add(kSerSClkCfg, p.clock.serClkCfg, "serial clock (secondary)");
  add(kClkSel, p.clock.level & 7u, "the source level");
  add(kUartLoopback, o.loopback ? (kLoopRxTx | kLoopCtsRts) : 0u, o.loopback ? "internal loopback" : "no loopback");
  add(kUartTxTransCfg, o.hwFlow ? 0u : kUartCtsMask, o.hwFlow ? "no parity, CTS honoured" : "no parity, CTS ignored");
  add(kUartTxParity, 0, "TX parity off");
  add(kUartRxTransCfg, 0, "no RX parity");
  add(kUartRxParity, 0, "RX parity off");
  add(kUartTxWordLen, 8, "8 data bits (TX)");
  add(kUartRxWordLen, 8, "8 data bits (RX)");
  add(kUartTxStopBits, 0, "1 stop bit");
  p.ok = !p.overflow;
  if (!p.ok) p.why = "the write list overflowed";
  return p;
}
// Writes the plan ORs into the register instead of replacing it (geni_se_io_init's and geni_se_init's read-modify-writes). The
// status bits are enabled in M/S_IRQ_EN while SE_IRQ_EN keeps them from the GIC: they latch and are polled (ErhaiTouch's rule).
constexpr bool planOrs(uint32_t offset)
{
  return offset == kCgcCtrl || offset == kDmaGeneralCfg || offset == kMIrqEn || offset == kSIrqEn;
}

// FIFO words: four bytes each, the first byte in bits 7:0 (uartPacking). RX: RX_FIFO_STATUS gives the word count and, with
// RX_LAST, how many bytes of the last word are valid (0 = all four).
inline uint32_t packWord(const uint8_t *bytes, size_t n)
{
  uint32_t w = 0;
  for (size_t i = 0; i < n && i < 4; ++i) w |= uint32_t(bytes[i]) << (8 * i);
  return w;
}
inline size_t unpackWord(uint32_t w, uint8_t *bytes, size_t n)
{
  size_t i = 0;
  for (; i < n && i < 4; ++i) bytes[i] = uint8_t(w >> (8 * i));
  return i;
}
struct RxStatus {
  uint32_t words;
  bool last;
  unsigned lastBytes;   // valid bytes in the last word when `last`
};
inline RxStatus decodeRxStatus(uint32_t v)
{
  const unsigned valid = (v >> kRxLastValidShift) & 7u;
  return {v & kRxWordsMask, (v & kRxLast) != 0, valid ? valid : 4u};
}
// The bytes waiting in the RX FIFO.
inline uint32_t rxBytes(const RxStatus &r)
{
  if (!r.words) return 0;
  return r.last ? (r.words - 1) * 4 + r.lastBytes : r.words * 4;
}

}  // namespace geni
