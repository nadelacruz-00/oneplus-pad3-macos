// SPDX-License-Identifier: BSD-2-Clause-Patent
// Origin: lenzhang/UniXNU-xiaomipad8pro@2438556c77c90c22c7b76e57eb8b40c44b35f1af
#ifndef SM8750_THERMAL_PMIC_ADC_H
#define SM8750_THERMAL_PMIC_ADC_H
#include <stdint.h>
#include <Sm8750Spmi.h>   // the SPMI lock and the transactions every kext shares
#include "ErhaiThermalBoard.h"
#include "Thermistor.h"

namespace sm8750thermal::adc {

// ------------------------------------------------------------------------------------------------------------- the arbiter
constexpr uint32_t kMaxApids = 1024, kApidMap = 0x2000, kObsvStride = 0x20, kChnlStride = 0x1000;
constexpr uint32_t kChCmd = 0x00, kChStatus = 0x08, kChWdata0 = 0x10, kChWdata1 = 0x14, kChRdata0 = 0x18, kChRdata1 = 0x1c;
constexpr uint32_t kOpExtWriteL = 0, kOpExtReadL = 1;
constexpr uint32_t kChDone = 1u << 0, kChFailure = 1u << 1, kChDenied = 1u << 2, kChDropped = 1u << 3;
constexpr unsigned kChPolls = 1000;   // x 1 us, Linux's PMIC_ARB_TIMEOUT_US

// ------------------------------------------------------------------------------------------------------------- the ADC SDAM
constexpr uint16_t kSdamBase = 0x9000, kSdam1Base = 0x9100;
constexpr uint16_t kAdcPpid = uint16_t(0 << 8 | kSdamBase >> 8);   // PMK8550 (SID 0), peripheral 0x90
constexpr uint8_t kRegType = 0x04, kRegSubtype = 0x05, kRegSdamSize = 0x44, kRegHs = 0x45, kRegStatus1 = 0x46, kRegEocSts = 0x4a,
                  kRegEocClr = 0x4b, kRegConvErrClr = 0x4e, kRegSid = 0x4f, kRegPerphCh = 0x50, kRegTimerSel = 0x51,
                  kRegDigParam = 0x52, kRegFastAvg = 0x53, kRegChSel = 0x54, kRegDelayCtl = 0x55, kRegData0 = 0x5c,
                  kRegConvReq = 0xe5;
constexpr uint8_t kHsReady = 0x01, kHsBusy = 0x80, kStatus1Fault = 0x80, kStatus1Eoc = 0x01, kEocChan0 = 0x01, kClearReq = 0x01,
                  kChanConvReq = 0x80, kTimeImmediate = 0x01, kFastAvgEnable = 0x80, kConvReqStart = 0x01;
constexpr uint8_t kDigCalShift = 4, kDigCalMask = 0x30, kDigDecShift = 2, kDigDecMask = 0x0c, kCalRatiometric = 1;
constexpr uint8_t kSidBusShift = 5, kSettleMask = 0x0f;
constexpr unsigned kConfigBytes = 7;   // 0x4f SID .. 0x55 DELAY_CTL
constexpr unsigned kStatusBytes = 5;   // 0x46 STATUS1 .. 0x4a EOC_STS

constexpr bool writableByte(unsigned r)
{
  return r == kRegEocClr || r == kRegConvErrClr || (r >= kRegSid && r <= kRegDelayCtl) || r == kRegConvReq;
}
// The write allowlist: every byte of [reg, reg + bytes) one of the conversion registers.
constexpr bool writable(unsigned reg, unsigned bytes)
{
  if (!bytes || bytes > 8 || reg + bytes > 0x100) return false;
  for (unsigned i = 0; i < bytes; ++i)
    if (!writableByte(reg + i)) return false;
  return true;
}

// The plausible range of a board reading: the part's rated range. Outside: the channel is disabled (a broken or absent sensor).
constexpr int32_t kMinMilliC = -40000, kMaxMilliC = 125000;

// ------------------------------------------------------------------------------------------------------------- access
// The windows: core, cnfg and obsv as above (obsv: EE 0's 1024 observer channels), chnl = the read/write channel page of the ADC
// SDAM's APID only (mapped by the caller after find()). rd/wr take a window and a byte offset into it; wr is only ever used on obsv
// (a read command) and chnl. delayUs waits at least that long (it may sleep); nowUs is a monotonic clock.
enum class Win : uint8_t { core, cnfg, obsv, chnl };
struct Io {
  void *ctx;
  uint32_t (*rd)(void *ctx, Win w, uint32_t offset);
  void (*wr)(void *ctx, Win w, uint32_t offset, uint32_t value);
  void (*delayUs)(void *ctx, uint32_t us);
  uint64_t (*nowUs)(void *ctx);
};

enum class Err : uint8_t {
  none,
  // the shared machinery: the ADC stops for the boot
  notArbiterV7,     // the arbiter is not a v7 one (or its windows read nonsense)
  noApid,           // PPID 0x090 is not in the APID map
  notOwned,         // its APID is another EE's: this processor may not write it
  spmiFailed,       // an arbiter transaction ended with failure or dropped
  spmiDenied,       // ... denied
  spmiTimeout,      // ... never done (1000 us)
  handshake,        // HS never ready with CONV_REQ clear (20 ms)
  eocStuck,         // a stale EOC that a status clear did not clear
  faultStuck,       // a stale conversion fault that a status clear did not clear
  configMismatch,   // the command bytes read back differ from those written
  refused,          // a write outside the allowlist or without the channel (a bug: never sent)
  // one channel: that channel is disabled
  convTimeout,      // no end of conversion (600 ms)
  convFault,        // the PBS flagged a conversion fault
  invalidData,      // Gen3's no-data code 0x8000
  open,             // a code at full scale: no thermistor (open input)
  shorted,          // a code of 0 (or a negative one): input at ground
  implausible,      // a temperature outside -40..125 C
  badChannel,       // a channel description that cannot be encoded (a bug)
};
constexpr bool isGlobal(Err e) { return e != Err::none && e < Err::convTimeout; }
inline const char *errName(Err e)
{
  switch (e) {
    case Err::none: return "ok";
    case Err::notArbiterV7: return "not an SPMI arbiter v7";
    case Err::noApid: return "SDAM 0x9000 (PPID 0x090) not in the APID map";
    case Err::notOwned: return "SDAM 0x9000's APID belongs to another EE";
    case Err::spmiFailed: return "SPMI transaction failed";
    case Err::spmiDenied: return "SPMI transaction denied";
    case Err::spmiTimeout: return "SPMI transaction timed out";
    case Err::handshake: return "PBS handshake never ready (20 ms)";
    case Err::eocStuck: return "a stale end-of-conversion does not clear";
    case Err::faultStuck: return "a stale conversion fault does not clear";
    case Err::configMismatch: return "command bytes read back differ";
    case Err::refused: return "write refused (outside the allowlist)";
    case Err::convTimeout: return "no end of conversion (600 ms)";
    case Err::convFault: return "conversion fault";
    case Err::invalidData: return "no-data code 0x8000";
    case Err::open: return "open input (code at full scale)";
    case Err::shorted: return "shorted input (code 0 or negative)";
    case Err::implausible: return "temperature outside -40..125 C";
    case Err::badChannel: return "channel settings not encodable";
  }
  return "?";
}

struct Arbiter {
  uint32_t version = 0, count = 0;
  bool v7 = false;
};
inline Arbiter readArbiter(const Io &io)
{
  Arbiter a;
  a.version = io.rd(io.ctx, Win::core, 0);
  a.count = io.rd(io.ctx, Win::core, 4) & 0x7ffu;
  a.v7 = (a.version >> 28) == 7 && a.count && a.count <= kMaxApids;
  return a;
}

struct Apid {
  int apid = -1;          // -1: the PPID is not in the map
  uint32_t owner = 0;     // the owner EE of the entry chosen
  unsigned entries = 0;   // map entries with this PPID
};
// The APID of a PPID; an entry owned by EE 0 wins (Linux's choice for its writes).
inline Apid findApid(const Io &io, const Arbiter &a, uint16_t ppid)
{
  Apid f;
  for (uint32_t i = 0; a.v7 && i < a.count; ++i) {
    const uint32_t map = io.rd(io.ctx, Win::core, kApidMap + 4 * i);
    if (!map || ((map >> 8) & 0xfffu) != ppid) continue;
    ++f.entries;
    const uint32_t owner = io.rd(io.ctx, Win::cnfg, 4 * i) & 7u;
    if (f.apid < 0 || (owner == 0 && f.owner != 0)) {
      f.apid = int(i);
      f.owner = owner;
    }
  }
  return f;
}

// One arbiter channel's transactions. Reads go through EE 0's observer channel of any APID; writes only through the chnl window
// (the ADC SDAM's own APID), only while `writes` is set, only to writable() bytes.
struct Bus {
  Io io{};
  int apid = -1;
  bool writes = false;
  uint32_t lastStatus = 0;
  uint32_t reads = 0, writeCount = 0;

  // A transaction's end as this file's error: denied, failed (failure or dropped), timed out.
  static Err errOf(sm8750spmi::Result r, uint32_t st)
  {
    return r == sm8750spmi::Result::ok        ? Err::none
           : r == sm8750spmi::Result::timeout ? Err::spmiTimeout
           : (st & kChDenied)                ? Err::spmiDenied
                                             : Err::spmiFailed;
  }
  // Serialize the transaction with other users of the PMIC arbiter.
  Err readApid(int a, unsigned reg, uint8_t *buf, unsigned bytes)
  {
    if (a < 0 || uint32_t(a) >= kMaxApids || !bytes || bytes > 8 || reg + bytes > 0x100) return Err::refused;
    const uint32_t ch = kObsvStride * uint32_t(a);
    uint32_t st = 0;
    const sm8750spmi::Result r = sm8750spmi::read([&](uint32_t off) { return io.rd(io.ctx, Win::obsv, ch + off); },
                                                [&](uint32_t off, uint32_t v) { io.wr(io.ctx, Win::obsv, ch + off, v); },
                                                [&](unsigned us) { io.delayUs(io.ctx, us); }, uint8_t(reg), buf, bytes, &st);
    lastStatus = st;
    const Err e = errOf(r, st);
    if (e == Err::none) ++reads;
    return e;
  }
  Err read(unsigned reg, uint8_t *buf, unsigned bytes) { return readApid(apid, reg, buf, bytes); }
  // One write through the ADC APID's own channel (the data, the command, the poll in one hold). Not retried.
  Err write(unsigned reg, const uint8_t *buf, unsigned bytes)
  {
    if (!writes || apid < 0 || !writable(reg, bytes)) return Err::refused;
    uint32_t st = 0;
    const sm8750spmi::Result r = sm8750spmi::write([&](uint32_t off) { return io.rd(io.ctx, Win::chnl, off); },
                                                 [&](uint32_t off, uint32_t v) { io.wr(io.ctx, Win::chnl, off, v); },
                                                 [&](unsigned us) { io.delayUs(io.ctx, us); }, uint8_t(reg), buf, bytes, &st);
    ++writeCount;
    lastStatus = st;
    return errOf(r, st);
  }
};

// The waits (Linux's worst cases with a margin). A wait spins at spinUs for its first spinForUs, then polls every sleepUs.
struct Timing {
  uint32_t spinUs = 100, spinForUs = 1000, sleepUs = 1000;
  uint32_t readyTimeoutUs = 20000;   // HS ready and CONV_REQ 0 (Linux: 150 x 100 us)
  uint32_t eocTimeoutUs = 600000;    // the end of a conversion (Linux: 501 ms)
};

struct Reading {
  uint16_t code = 0;
  uint64_t ohms = 0;
  int32_t milliC = 0;
  uint32_t us = 0;   // the conversion's duration, handshake to status clear
};

// The code of a channel as a resistance and a temperature, or why not.
inline Err scale(const ChannelDesc &c, Reading &r)
{
  const uint32_t fs = c.fullScale();
  if (c.gen == Gen::gen3 && r.code == kInvalidCodeGen3) return Err::invalidData;
  if (r.code == 0 || (c.gen == Gen::gen3 && (r.code & 0x8000))) return Err::shorted;
  if (r.code >= fs) return Err::open;
  r.ohms = ntc::ohmsOf(r.code, fs, kPullUpOhms);
  r.milliC = ntc::milliC(r.ohms);
  return Err::none;
}

// The 7 command bytes of an immediate conversion of channel c, from the 7 found (DIG_PARAM keeps its other bits, as Linux does).
inline void commandBytes(const ChannelDesc &c, const uint8_t found[kConfigBytes], uint8_t out[kConfigBytes])
{
  out[0] = uint8_t(c.bus() << kSidBusShift | c.sid());
  out[1] = kChanConvReq | 0;   // SDAM channel 0, a conversion request
  out[2] = kTimeImmediate;
  out[3] = uint8_t((found[3] & ~(kDigCalMask | kDigDecMask)) | kCalRatiometric << kDigCalShift |
                   uint8_t(decimationIndex(c.decimation)) << kDigDecShift);
  out[4] = kFastAvgEnable | 0;  // one sample
  out[5] = c.channel();
  out[6] = uint8_t(settleIndex(c.settleUs)) & kSettleMask;
}

// What the SDAM holds before the first conversion (reads only).
struct Survey {
  uint8_t type = 0, subtype = 0, size = 0, hs = 0, status1 = 0, eoc = 0, convReq = 0;
  uint8_t command[kConfigBytes] = {};
};

class Adc {
 public:
  Bus bus;
  Timing timing;
  Arbiter arbiter;
  Apid where;
  Err stopped = Err::none;   // set: no more conversions this boot
  uint8_t lastHs = 0, lastConvReq = 0, lastStatus1 = 0, lastEoc = 0;   // what a failed wait saw last
  uint32_t staleClears = 0, conversions = 0, failures = 0, maxUs = 0;
  uint64_t totalUs = 0;

  // Reads only: the arbiter, the APID of the ADC's SDAM 0 and its owner. none = the caller may map the APID's read/write channel
  // (kSpmiChnls + kChnlStride * where.apid) and call enableWrites().
  Err find(const Io &io)
  {
    bus.io = io;
    arbiter = readArbiter(io);
    if (!arbiter.v7) return stop(Err::notArbiterV7);
    where = findApid(io, arbiter, kAdcPpid);
    if (where.apid < 0) return stop(Err::noApid);
    bus.apid = where.apid;
    if (where.owner != 0) return stop(Err::notOwned);
    return Err::none;
  }
  void enableWrites() { bus.writes = stopped == Err::none && where.apid >= 0 && where.owner == 0; }

  Err survey(Survey &s)
  {
    uint8_t b[3];
    Err e;
    if ((e = bus.read(kRegType, b, 2)) != Err::none) return stop(e);
    s.type = b[0];
    s.subtype = b[1];
    if ((e = bus.read(kRegSdamSize, b, 3)) != Err::none) return stop(e);
    s.size = b[0];
    s.hs = b[1];
    s.status1 = b[2];
    if ((e = bus.read(kRegEocSts, &s.eoc, 1)) != Err::none) return stop(e);
    if ((e = bus.read(kRegSid, s.command, kConfigBytes)) != Err::none) return stop(e);
    if ((e = bus.read(kRegConvReq, &s.convReq, 1)) != Err::none) return stop(e);
    return Err::none;
  }

  Err convert(const ChannelDesc &c, Reading &r)
  {
    r = Reading();
    if (stopped != Err::none) return stopped;
    if (decimationIndex(c.decimation) < 0 || settleIndex(c.settleUs) < 0) return Err::badChannel;
    const uint64_t t0 = now();
    Err e = waitReady();
    if (e != Err::none) return fail(stop(e));
    uint8_t st[kStatusBytes];
    if ((e = bus.read(kRegStatus1, st, kStatusBytes)) != Err::none) return fail(stop(e));
    if (st[0] & kStatus1Fault) {   // a fault nobody cleared
      ++staleClears;
      if ((e = statusClear(kRegConvErrClr, kClearReq)) != Err::none || (e = waitReady()) != Err::none ||
          (e = bus.read(kRegStatus1, st, kStatusBytes)) != Err::none)
        return fail(stop(e));
      if (st[0] & kStatus1Fault) return fail(stop(Err::faultStuck));
    }
    if (st[4] & kEocChan0) {       // an end of conversion nobody cleared: it would end this one at once
      ++staleClears;
      if ((e = statusClear(kRegEocClr, kEocChan0)) != Err::none || (e = waitReady()) != Err::none ||
          (e = bus.read(kRegStatus1, st, kStatusBytes)) != Err::none)
        return fail(stop(e));
      if (st[4] & kEocChan0) return fail(stop(Err::eocStuck));
    }
    uint8_t found[kConfigBytes], cmd[kConfigBytes], back[kConfigBytes];
    if ((e = bus.read(kRegSid, found, kConfigBytes)) != Err::none) return fail(stop(e));
    commandBytes(c, found, cmd);
    if ((e = bus.write(kRegSid, cmd, kConfigBytes)) != Err::none) return fail(stop(e));
    if ((e = bus.read(kRegSid, back, kConfigBytes)) != Err::none) return fail(stop(e));
    for (unsigned i = 0; i < kConfigBytes; ++i)
      if (back[i] != cmd[i]) return fail(stop(Err::configMismatch));
    const uint8_t start = kConvReqStart;
    if ((e = bus.write(kRegConvReq, &start, 1)) != Err::none) return fail(stop(e));
    const uint64_t began = now();
    for (unsigned i = 0;; ++i) {
      if ((e = bus.read(kRegStatus1, st, kStatusBytes)) != Err::none) return fail(stop(e));
      lastStatus1 = st[0];
      lastEoc = st[4];
      if (st[0] & kStatus1Fault) {
        if ((e = statusClear(kRegConvErrClr, kClearReq)) != Err::none) return fail(stop(e));
        return fail(Err::convFault);
      }
      if (st[4] & kEocChan0) break;
      const uint64_t waited = now() - began;
      if (waited >= timing.eocTimeoutUs || i > maxPolls(timing.eocTimeoutUs)) return fail(Err::convTimeout);
      pause(waited);
    }
    uint8_t d[2];
    if ((e = bus.read(kRegData0, d, 2)) != Err::none) return fail(stop(e));
    r.code = uint16_t(d[0] | d[1] << 8);
    if ((e = statusClear(kRegEocClr, kEocChan0)) != Err::none) return fail(stop(e));
    r.us = uint32_t(now() - t0);
    ++conversions;
    totalUs += r.us;
    if (r.us > maxUs) maxUs = r.us;
    e = scale(c, r);
    return e == Err::none ? e : fail(e);
  }

 private:
  uint64_t now() const { return bus.io.nowUs(bus.io.ctx); }
  unsigned maxPolls(uint32_t timeoutUs) const { return timeoutUs / (timing.spinUs ? timing.spinUs : 1) + 16; }   // a stuck clock
  void pause(uint64_t waited) { bus.io.delayUs(bus.io.ctx, waited < timing.spinForUs ? timing.spinUs : timing.sleepUs); }
  Err stop(Err e)
  {
    if (isGlobal(e) && stopped == Err::none) stopped = e;
    return e;
  }
  Err fail(Err e)
  {
    ++failures;
    return e;
  }
  // HS ready and no trigger pending.
  Err waitReady()
  {
    const uint64_t began = now();
    for (unsigned i = 0;; ++i) {
      uint8_t hs = 0, req = 0;
      Err e = bus.read(kRegHs, &hs, 1);
      if (e != Err::none) return e;
      lastHs = hs;
      if (hs == kHsReady) {
        if ((e = bus.read(kRegConvReq, &req, 1)) != Err::none) return e;
        lastConvReq = req;
        if (!req) return Err::none;
      }
      const uint64_t waited = now() - began;
      if (waited >= timing.readyTimeoutUs || i > maxPolls(timing.readyTimeoutUs)) return Err::handshake;
      pause(waited);
    }
  }
  // Linux's status clear: the clear bit, then PERPH_CH = 0 (this request only clears) and the trigger.
  Err statusClear(uint8_t reg, uint8_t value)
  {
    const uint8_t zero = 0, start = kConvReqStart;
    Err e = bus.write(reg, &value, 1);
    if (e == Err::none) e = bus.write(kRegPerphCh, &zero, 1);
    if (e == Err::none) e = bus.write(kRegConvReq, &start, 1);
    return e;
  }
};

} // namespace sm8750thermal::adc
#endif
