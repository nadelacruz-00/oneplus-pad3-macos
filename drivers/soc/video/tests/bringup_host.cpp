// SPDX-License-Identifier: BSD-2-Clause-Patent
// Origin: https://github.com/lenzhang/UniXNU-xiaomipad8pro commit 3365412ecd7bfe63fd7a7c83e309a25c8bec6119
// Host tests of Sm8750Video's core (VideoBringup.h and the headers under it) against one model of the SoC:
//   - GCC's video branches; VIDEO_CC (PLL0 that locks only when configured and running, the shared RCG whose update completes only
//     on a running source, GDSCs whose CFG reports power-up/down, branches that run only inside a powered GDSC on a running RCG, the
//     free-running clock's memory enable); the core's controller and codec registers, refused (a violation) whenever their GDSC or
//     clocks are off; VIDEO_CC refused while its rails (MXC/MMCX from our RPMh votes) or GCC's video AHB are off;
//   - the RPMh votes (accepted or refused) and a cmd-db image; the boot display's
//     MMCX vote (NOM_L1) that a lower vote would take away;
//   - the secure world (PAS 9, MP_VIDEO_VAR, SET_REMOTE_STATE, PAS shutdown; the hold of the secure-call lock at each call; the
//     metadata blob and the carveout's contents checked at auth_and_reset);
//   - the apps SMMU (stream-match groups, banks, TLB maintenance) and a firmware that reaches the queue table and queues only by
//     walking our bank's table (SEP 0 faults every IOVA with bit 31 set, as this hypervisor family does), boots on CTRL_INIT when
//     the UC region is right, answers SYS_INIT / IMAGE_VERSION / PC_PREP in the message queue and writes the debug queue;
//   - every fault the sequences must survive: each wait made to fail, each secure call refused, no answer, a system error, a
//     malformed answer. After each: everything off, the votes dropped, no violation.
//   c++ -std=c++20 -Wall -Wextra -Werror -I.. bringup_host.cpp QcomMdt.o -o /tmp/bringup_host && /tmp/bringup_host
//   (VIDEO_HOST_ECHO=1 prints every log line; VIDEO_HOST_FW=<path> also checks the owner's vpu35_4v.mbn against the real pin.)
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>
#include <CommonCrypto/CommonDigest.h>
#include "VideoBringup.h"
#include "tests/CmdDbImage.h"

using namespace sm8750video;
static int failures;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)

// ------------------------------------------------------------------------------------------------------------- the cmd-db
// ARC tables (vlvl per hlvl) and BCM addresses as SM8750's cmd-db has their shape.
static const uint16_t kMxcLevels[] = {0x0, 0x10, 0x30, 0x40, 0x80, 0xc0, 0x100, 0x140, 0x180};
static const uint16_t kMmcxLevels[] = {0x0, 0x10, 0x30, 0x38, 0x40, 0x80, 0xc0, 0x100, 0x140, 0x150, 0x180};
static const uint16_t kCxLevels[] = {0x0, 0x10, 0x40, 0x80, 0x100, 0x140, 0x180};
constexpr uint32_t kAddrCx = 0x30000, kAddrMxc = 0x30050, kAddrMmcx = 0x30060, kAddrSh0 = 0x50000, kAddrMm0 = 0x50030, kAddrMm1 = 0x50034;
constexpr uint32_t kMxcSvs = 4, kMxcLowSvs = 3, kMmcxLowSvs = 4, kMmcxNomL1 = 8;

static std::vector<uint8_t> makeCmdDb(bool mmcx = true)
{
  static const CmdDbImageBcm bcm = {1000, 32, 1, 0};
  static const CmdDbImageEntry arcs[] = {{"cx.lvl", kAddrCx, kCxLevels, sizeof kCxLevels}, {"mxc.lvl", kAddrMxc, kMxcLevels, sizeof kMxcLevels},
                                         {"mmcx.lvl", kAddrMmcx, kMmcxLevels, sizeof kMmcxLevels}};
  static const CmdDbImageEntry bcms[] = {{"SH0", kAddrSh0, &bcm, 8}, {"MM0", kAddrMm0, &bcm, 8}, {"MM1", kAddrMm1, &bcm, 8}};
  std::vector<uint8_t> db(Sm8750CmdDbBytes);
  cmd_db_image_slave(db.data(), Sm8750CmdDbSlaveArc, arcs, mmcx ? 3 : 2);
  cmd_db_image_slave(db.data(), Sm8750CmdDbSlaveBcm, bcms, 3);
  return db;
}

// ------------------------------------------------------------------------------------------------------ the firmware image
// A small signed-image layout of the real one's shape: PT_NULL headers segment, relocatable PT_LOADs (one with a memory-only tail,
// one memory-only), the hash segment at the end of the file.
struct ImageSpec {
  bool noHash = false, outside = false, notElf = false;
};
constexpr uint32_t kImgMin = 0xf500000;
static void put16(std::vector<uint8_t> &b, size_t at, uint32_t v)
{
  b[at] = uint8_t(v);
  b[at + 1] = uint8_t(v >> 8);
}
static void put32(std::vector<uint8_t> &b, size_t at, uint32_t v)
{
  put16(b, at, v);
  put16(b, at + 2, v >> 16);
}
static std::vector<uint8_t> makeImage(const ImageSpec &s = {})
{
  const unsigned n = 5;
  std::vector<uint8_t> f(0x2100, 0);
  for (size_t i = 0x1000; i < f.size(); ++i) f[i] = uint8_t(i * 7 + 3);
  const uint8_t ident[] = {0x7f, 'E', 'L', 'F', 1, 1, 1, 0};
  for (unsigned i = 0; i < 8; ++i) f[i] = ident[i];
  if (s.notElf) f[1] = 'X';
  put16(f, 16, 2);
  put16(f, 18, 0xa4);
  put32(f, 20, 1);
  put32(f, 24, kImgMin);
  put32(f, 28, 52);
  put16(f, 40, 52);
  put16(f, 42, 32);
  put16(f, 44, n);
  struct Ph {
    uint32_t type, off, pa, fsz, msz, flags;
  } ph[n] = {
      {0, 0, 0, 52 + 32 * n, 0, 0x7000000},
      {1, 0x1000, kImgMin, 0x800, 0x800, 0x8000005},
      {1, 0x1800, kImgMin + 0x1000, 0x400, 0x2000, 0x8000006},
      {1, 0, kImgMin + (s.outside ? 0x900000u : 0x100000u), 0, 0x1000, 0x8000006},
      {0, 0x2000, 0, 0x100, 0x100, s.noHash ? 0x7000000u : 0x2000000u},
  };
  for (unsigned i = 0; i < n; ++i) {
    const size_t p = 52 + 32 * i;
    put32(f, p, ph[i].type);
    put32(f, p + 4, ph[i].off);
    put32(f, p + 8, ph[i].pa);
    put32(f, p + 12, ph[i].pa);
    put32(f, p + 16, ph[i].fsz);
    put32(f, p + 20, ph[i].msz);
    put32(f, p + 24, ph[i].flags);
    put32(f, p + 28, 0x1000);
  }
  return f;
}
static void sha256(const uint8_t *p, uint64_t n, uint8_t out[32]) { CC_SHA256(p, CC_LONG(n), out); }

// ------------------------------------------------------------------------------------------------------------------ the SoC
struct Faults {
  bool gccStuck = false, gdscStuck = false, codecGdscStuck = false, pllNoLock = false, pllNoLatchAck = false, rcgStuck = false,
       branchStuck = false, wrongDivider = false, rpmhFails = false, lpiDeny = false,
       cpuLpiStuck = false, notIdle = false, noCmdDb = false, noFile = false, dmaFail = false, fwNoBoot = false, fwBadUc = false,
       fwNoReply = false, fwInitFail = false, fwSysError = false, fwNoVersion = false, fwNotIdle = false, smmuExisting = false,
       smmuNoBank = false, tlbStuck = false, sepFaults = true, s1BadTcr = false, s1BadSctlr = false,
       releaseSmrStuck = false, faultIgnored = false;
  std::string scmFail;   // the secure call to refuse ("init", "memsetup", "auth", "mpvideovar", "shutdown", "remote0", "remote1")
};

struct Model {
  // ---------------------------------------------------------------------------------------------------- bookkeeping
  uint64_t now = 0;
  bool echo = std::getenv("VIDEO_HOST_ECHO") != nullptr;
  std::vector<std::string> lines, events, violations;
  std::vector<int> stages;
  Faults f;
  unsigned writes = 0, reads = 0, cleans = 0, smmuWrites = 0;
  void note(const char *fmt, ...) __attribute__((format(printf, 2, 3)))
  {
    char b[600];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    lines.push_back(b);
    if (echo) std::printf("  | %s\n", b);
  }
  void violation(const char *fmt, ...) __attribute__((format(printf, 2, 3)))
  {
    char b[300];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    if (violations.size() < 50) violations.push_back(b);
    if (echo) std::printf("  ! %s\n", b);
  }
  // The kernel's stage() (Sm8750Video.cpp): the stage word is kept, and one line is written for a stage that failed. The issue
  // asks that the fixtures count what the kernel writes; a kernel stage() that logged every stage would show here.
  void stage(int n, const char *what)
  {
    stages.push_back(n);
    if (n >= 0) return;
    char b[300];
    std::snprintf(b, sizeof b, "FAILED at stage %d: %s", -n, what);
    lines.push_back(b);
    if (echo) std::printf("  | %s\n", b);
  }
  void event(const std::string &e) { events.push_back(e); }
  unsigned count(const std::string &e) const
  {
    unsigned n = 0;
    for (const auto &x : events) n += x == e;
    return n;
  }
  int first(const std::string &e) const
  {
    for (size_t i = 0; i < events.size(); ++i)
      if (events[i] == e) return int(i);
    return -1;
  }
  int last(const std::string &e) const
  {
    for (size_t i = events.size(); i-- > 0;)
      if (events[i] == e) return int(i);
    return -1;
  }
  bool logged(const char *text) const
  {
    for (const auto &l : lines)
      if (l.find(text) != std::string::npos) return true;
    return false;
  }
  void delayUs(uint32_t us) { now += us; }
  void sleepMs(uint32_t ms) { now += uint64_t(ms) * 1000; }
  uint64_t nowUs() { return now; }
  void barrier() {}
  void cleanToPoc(const void *, uint64_t) { ++cleans; }

  // ------------------------------------------------------------------------------------------------------- registers
  std::map<uint64_t, uint32_t> r;
  uint32_t &R(uint64_t pa) { return r[pa]; }
  static bool in(uint64_t pa, uint64_t base, uint64_t bytes) { return pa >= base && pa < base + bytes; }

  Model()
  {
    // The tablet's cold survey: AHB is enabled-capable but hardware-gated while idle,
    // XO is kept off until Linux's probe sets CLK_ENABLE, and both AXI branches are HW_CTL.
    R(kGcc + kGccVideoAhb) = kCbcrHwcg;
    R(kGcc + kGccVideoXo) = 0;
    R(kGcc + kGccVideoAxi0) = kCbcrHwcg;
    R(kGcc + kGccVideoAxi1) = kCbcrHwcg;
    R(kVideoCc + kCcMvs0cGdsc) = kGdscCollapse | 0x00222000;
    R(kVideoCc + kCcMvs0Gdsc) = kGdscCollapse | 0x00222000;
    R(kVideoCc + kCcMvs0Clk) = kCbcrHwcg;
    R(kVideoCc + kCcMvs0FreerunMem) = kMemEnable;
    R(kVideoCc + kCcAhbClk) = 1;
    R(kVideoCc + kCcXoClk) = 1;
    R(kVideoCc + kCcSleepClk) = 1;
    cmddb = makeCmdDb();
    smmuInit();
    carve.assign(kCarveoutBytes, 0xaa);
    image = makeImage();
  }
  void coldAhbOff() { R(kGcc + kGccVideoAhb) = 0; }

  // ---------------------------------------------------------------------------------------------------------- rails
  uint32_t mxc = 0, mmcx = kMmcxNomL1, mm1 = kBcmMm1Off;   // the boot display holds MMCX at NOM_L1
  std::vector<uint8_t> cmddb;
  const uint8_t *cmdDb() { return f.noCmdDb ? nullptr : cmddb.data(); }
  bool rpmhWrite(const rpmh::Cmd *cmds, unsigned n)
  {
    if (f.rpmhFails) return false;
    for (unsigned i = 0; i < n; ++i) vote(cmds[i].addr, cmds[i].data);
    return true;
  }
  // The shared multimedia votes' words (Sm8750Gpu's sm8750_mm_votes / sm8750_mm_votes_owner in the kernel): Sm8750Video the only client
  // unless a test adds the camera's needs.
  volatile uint32_t mmWords_[SM8750_MM_WORDS] = {};
  volatile uint32_t mmLock_ = 0;
  volatile uint32_t *mmWords() { return mmWords_; }
  volatile uint32_t *mmLock() { return &mmLock_; }
  void (*duringPowerOn)(Model &) = nullptr;
  void vote(uint32_t addr, uint32_t data)
  {
    if (addr == kAddrMxc) {
      if (pllOut()) {
        const uint32_t needHlvl = oppNeedMxcHlvl(pllActiveL);
        if (data < needHlvl) violation("MXC lowered below active PLL0 OPP (hlvl %u < %u)", data, needHlvl);
      }
      mxc = data;
      event("vote mxc " + std::to_string(data));
    } else if (addr == kAddrMmcx) {
      if (pllOut()) {
        const uint32_t needHlvl = oppNeedMmcxHlvl(pllActiveL);
        if (data < needHlvl) violation("MMCX lowered below active PLL0 OPP (hlvl %u < %u)", data, needHlvl);
      }
      mmcx = data;
      event("vote mmcx " + std::to_string(data));
      if (data < kMmcxNomL1) violation("MMCX voted below the boot display's NOM_L1 (hlvl %u)", data);
    } else if (addr == kAddrMm1) {
      mm1 = data;
      if (data == kBcmMm1On && duringPowerOn) duringPowerOn(*this);
      event(data == kBcmMm1On ? "mm1 on" : data == kBcmMm1Off ? "mm1 off" : "mm1 ?");
    } else {
      violation("a vote for an RPMh address that is not the video's: %#x", addr);
    }
  }
  // ------------------------------------------------------------------------------------------------------------ GCC
  bool gccEn(uint32_t o) { return R(kGcc + o) & kCbcrEnable; }
  uint32_t gccRd(uint32_t o)
  {
    uint32_t v = R(kGcc + o);
    if (o == kGccVideoAhb || o == kGccVideoXo || o == kGccVideoAxi0 || o == kGccVideoAxi1) {
      const bool on = (v & kCbcrEnable) && !(f.gccStuck && o == kGccVideoAhb);
      // Linux's clk-branch halt check is skipped for HW_CTL branches: CLK_OFF remains set
      // while the hardware gate is idle, even though CLK_ENABLE is asserted.
      v = on && !(v & kCbcrHwcg) ? v & ~kCbcrOff : v | kCbcrOff;
    }
    return v;
  }
  void gccWr(uint32_t o, uint32_t v)
  {
    const uint32_t old = R(kGcc + o);
    if ((o == kGccVideoAxi0 || o == kGccVideoAxi1) && (v & kCbcrAres) && !(old & kCbcrAres)) {
      event(o == kGccVideoAxi0 ? "reset axi0" : "reset axi1");
      if (o == kGccVideoAxi0 ? mvs0On() : mvs0cOn()) violation("an ARES with its GDSC on");
    }
    if (o == kGccVideoAhb && !(v & 1)) violation("GCC video AHB turned off");
    R(kGcc + o) = v;
  }

  // ------------------------------------------------------------------------------------------------------- VIDEO_CC
  bool pcalDone = false, rcgPending = false, pllAckLatched = false;
  uint32_t rcgActive = 0;   // the CFG the RCG runs with
  uint32_t pllActiveL = 0, pllActiveAlpha = 0;
  static bool validOppL(uint32_t l)
  {
    for (unsigned i = 0; i < kVideoOppCount; ++i)
      if (kVideoOpps[i].pllL == l) return true;
    return false;
  }
  static uint32_t oppNeedMxcHlvl(uint32_t l)
  {
    uint32_t vlvl = kVlvlSvs;
    for (unsigned i = 0; i < kVideoOppCount; ++i)
      if (kVideoOpps[i].pllL == l) { vlvl = kVideoOpps[i].mxcVlvl; break; }
    for (unsigned h = 0; h < sizeof(kMxcLevels) / sizeof(kMxcLevels[0]); ++h)
      if (kMxcLevels[h] >= vlvl) return h;
    return 0;
  }
  static uint32_t oppNeedMmcxHlvl(uint32_t l)
  {
    uint32_t vlvl = kVlvlLowSvs;
    for (unsigned i = 0; i < kVideoOppCount; ++i)
      if (kVideoOpps[i].pllL == l) { vlvl = kVideoOpps[i].mmcxVlvl; break; }
    for (unsigned h = 0; h < sizeof(kMmcxLevels) / sizeof(kMmcxLevels[0]); ++h)
      if (kMmcxLevels[h] >= vlvl) return h;
    return 0;
  }
  bool vccOk()
  {
    const uint32_t v = gccRd(kGccVideoAhb);
    return (!(v & kCbcrOff) || ((v & (kCbcrEnable | kCbcrHwcg)) == (kCbcrEnable | kCbcrHwcg))) && mxc >= kMxcLowSvs &&
           mmcx >= kMmcxLowSvs;
  }
  bool pllLocked()
  {
    const uint64_t p = kVideoCc + kCcPll0;
    const uint32_t l = pllActiveL ? pllActiveL : (R(p + kPllL) & kPllLValMask);
    return R(p + kPllOpmode) == kPllRun && (R(p) & kPllResetN) && validOppL(l) && !f.pllNoLock;
  }
  bool pllOut() { return pllLocked() && (R(kVideoCc + kCcPll0) & kPllOutctrl) && (R(kVideoCc + kCcPll0 + kPllUserCtl) & 7) == 7; }
  bool rcgRunning() { return ((rcgActive >> 8) & 7) == 1 ? pllOut() : true; }
  bool mvs0cOn() { return !(R(kVideoCc + kCcMvs0cGdsc) & kGdscCollapse) && !f.gdscStuck; }
  bool mvs0On()
  {
    const uint32_t g = R(kVideoCc + kCcMvs0Gdsc);
    return mvs0cOn() && (!(g & kGdscCollapse) || (g & kGdscHwControl)) && !f.codecGdscStuck;
  }
  bool branchOn(uint32_t o)
  {
    const uint32_t v = R(kVideoCc + o);
    if (!(v & kCbcrEnable)) return false;
    switch (o) {
    case kCcMvs0cClk:
    case kCcMvs0cFreerun: return mvs0cOn() && rcgRunning() && !f.branchStuck;
    case kCcMvs0Clk: return mvs0On() && rcgRunning();
    case kCcMvs0Freerun: return mvs0On() && rcgRunning() && !(R(kVideoCc + kCcMvs0FreerunMem) & kMemEnable);
    default: return true;
    }
  }
  uint32_t ccRd(uint32_t o)
  {
    uint32_t v = R(kVideoCc + o);
    switch (o) {
    case kCcPll0:
      return (v & ~(kPllLockDet | kPllPcalNotDone | kPllAckLatch)) |
             (pllLocked() ? kPllLockDet : 0) |
             (pcalDone ? 0 : kPllPcalNotDone) |
             (pllAckLatched ? kPllAckLatch : 0);
    case kCcMvs0Rcg: {
      v &= ~(kRcgUpdate | kRcgRootOff);
      if (rcgPending) {
        v |= kRcgUpdate;
        const uint32_t cfg = R(kVideoCc + kCcMvs0Rcg + 4);
        const bool sourceOk = ((cfg >> 8) & 7) == 1 ? pllOut() : true;
        if (!f.rcgStuck && sourceOk && (R(kVideoCc + kCcMvs0Rcg) & kRcgRootEn)) {
          rcgPending = false;
          rcgActive = cfg;
          event(((cfg >> 8) & 7) == 1 ? "rcg pll0" : "rcg xo");
        }
      }
      const bool child = branchOn(kCcMvs0cClk) || branchOn(kCcMvs0cFreerun) || branchOn(kCcMvs0Clk) || branchOn(kCcMvs0Freerun);
      if (!(R(kVideoCc + kCcMvs0Rcg) & kRcgRootEn) && !child) v |= kRcgRootOff;
      return v;
    }
    case kCcMvs0cGdsc: return (v & ~kGdscPwrOn) | (mvs0cOn() ? kGdscPwrOn : 0);
    case kCcMvs0Gdsc: return (v & ~kGdscPwrOn) | (mvs0On() ? kGdscPwrOn : 0);
    case kCcMvs0cGdsc + kGdscCfg: return mvs0cOn() ? kGdscPowerUpComplete : kGdscPowerDownComplete;
    case kCcMvs0Gdsc + kGdscCfg: return mvs0On() ? kGdscPowerUpComplete : kGdscPowerDownComplete;
    case kCcMvs0cClk:
    case kCcMvs0cFreerun:
    case kCcMvs0Clk:
    case kCcMvs0Freerun:
    case kCcAhbClk:
    case kCcXoClk:
    case kCcSleepClk: return branchOn(o) ? v & ~kCbcrOff : v | kCbcrOff;
    case kCcMvs0FreerunMem: return (v & ~kMemAck) | ((v & kMemEnable) ? 0 : kMemAck);
    case kCcMvs0Div: return f.wrongDivider ? 0 : kMvs0DivFor240;
    }
    return v;
  }
  void ccWr(uint32_t o, uint32_t v)
  {
    const bool wasC = mvs0cOn(), wasD = mvs0On();
    if (o == kCcMvs0Div) violation("a write to a read-only divider");
    if (o == kCcMvs0Rcg && (v & kRcgUpdate)) rcgPending = true;
    if ((o == kCcMvs0cFreerun || o == kCcMvs0Freerun) && (v & kCbcrAres) && !(R(kVideoCc + o) & kCbcrAres)) {
      event(o == kCcMvs0cFreerun ? "reset core" : "reset vcodec0");
      if (mvs0cOn()) violation("a VIDEO_CC ARES with the controller GDSC on");
    }
    if ((o == kCcMvs0cClk || o == kCcMvs0Clk) && (v & kCbcrEnable) && !(R(kVideoCc + o) & kCbcrEnable)) {
      if (!mvs0cOn()) violation("a core clock enabled with its GDSC off");
      if (mxc < kMxcSvs) violation("the core clock on below MXC svs");
    }
    const uint32_t prevMode = (o == kCcPll0) ? R(kVideoCc + kCcPll0) : 0;
    R(kVideoCc + o) = v & (o == kCcMvs0Rcg ? ~kRcgUpdate : ~0u);
    if (o == kCcPll0 + kPllL && R(kVideoCc + kCcPll0 + kPllOpmode) != kPllRun) {
      pllActiveL = v & kPllLValMask;
    }
    if (o == kCcPll0 + kPllAlpha && R(kVideoCc + kCcPll0 + kPllOpmode) != kPllRun) {
      pllActiveAlpha = v & 0xffffu;
    }
    if (o == kCcPll0) {
      if ((v & kPllLatchInput) && !(prevMode & kPllLatchInput)) {
        if (!f.pllNoLatchAck) {
          const uint32_t newL = R(kVideoCc + kCcPll0 + kPllL) & kPllLValMask;
          const uint32_t newAlpha = R(kVideoCc + kCcPll0 + kPllAlpha) & 0xffffu;
          if (!validOppL(newL)) violation("PLL0 latched invalid L_VAL %#x", newL);
          if (mxc < oppNeedMxcHlvl(newL)) violation("PLL0 latched L=%#x above MXC hlvl %u", newL, mxc);
          if (mmcx < oppNeedMmcxHlvl(newL)) violation("PLL0 latched L=%#x above MMCX hlvl %u", newL, mmcx);
          pllActiveL = newL;
          pllActiveAlpha = newAlpha;
          pllAckLatched = true;
          event("pll latch " + std::to_string(newL));
        }
      } else if (!(v & kPllLatchInput)) {
        pllAckLatched = false;
      }
    }
    if (o == kCcPll0 + kPllOpmode && v == kPllRun) {
      const uint32_t runL = R(kVideoCc + kCcPll0 + kPllL) & kPllLValMask;
      if (validOppL(runL)) {
        if (mxc < oppNeedMxcHlvl(runL)) violation("PLL0 enabled at L=%#x above MXC hlvl %u", runL, mxc);
        if (mmcx < oppNeedMmcxHlvl(runL)) violation("PLL0 enabled at L=%#x above MMCX hlvl %u", runL, mmcx);
      }
      if (pllLocked()) pcalDone = true;
    }
    const bool isC = mvs0cOn(), isD = mvs0On();
    if (!wasC && isC) event("gdsc mvs0c on");
    if (wasC && !isC) {
      event("gdsc mvs0c off");
      coreReset();
    }
    if (!wasD && isD) {
      event("gdsc mvs0 on");
      if (!isC) violation("MVS0 on without MVS0C");
    }
    if (wasD && !isD) event("gdsc mvs0 off");
    for (uint32_t b : {kCcMvs0cClk, kCcMvs0cFreerun, kCcMvs0Clk, kCcMvs0Freerun})
      if (o == b) event(std::string("branch ") + std::to_string(b) + ((v & 1) ? " on" : " off"));
  }

  // ------------------------------------------------------------------------------------------------------------ the core
  bool ctrlOn() { return mvs0cOn() && gccEn(kGccVideoAxi1) && branchOn(kCcMvs0cClk) && branchOn(kCcMvs0cFreerun); }
  bool codecOn() { return ctrlOn() && mvs0On() && gccEn(kGccVideoAxi0) && branchOn(kCcMvs0Clk) && branchOn(kCcMvs0Freerun); }
  void coreReset()
  {
    for (auto it = r.lower_bound(kIris); it != r.end() && it->first < kIris + kIrisBytes;) it = r.erase(it);
    fw.hfiUp = false;
    fw.pcReady = false;
    fw.ucError = 0;
  }
  uint32_t irisRd(uint32_t o)
  {
    if (o >= kVcodecIdleStatus && o < kVcodecIdleStatus + 4 * kVppPipes) return f.notIdle ? 0 : kVcodecIdle;
    switch (o) {
    case kCorePowerStatus: return codecOn() ? kCorePowered : 0;
    case kAonNocLpiStatus: return (R(kIris + kAonNocLpiCtl) & 1) ? (f.lpiDeny ? kLpiDeny : kLpiDone) : 0;
    case kCpuNocLpiStatus: return (R(kIris + kCpuNocLpiCtl) & 1) && !f.cpuLpiStuck ? kLpiDone : 0;
    case kAonVideoCtlNocLpiStatus: return (R(kIris + kAonVideoCtlNocLpiCtl) & 1) ? (f.lpiDeny ? kLpiDeny : kLpiDone) : 0;
    case kDebugBridgeLpiStatus: return 0;
    case kCtrlStatus: return ctrlStatus();
    case kTzCpuStatus: return fw.wfi ? 1 : 0;
    }
    return R(kIris + o);
  }
  void irisWr(uint32_t o, uint32_t v)
  {
    if (o == kCpuCsA2hSoftIntClr) violation("A2HSOFTINTCLR written");
    R(kIris + o) = v;
    if (o == kCtrlInit && (v & 1)) fwBoot();
    if (o == kCpuIcSoftInt) fwService();
    if (o == kAonNocLpiCtl && (v & 1)) event("lpi mvp");
    if (o == kCpuNocLpiCtl && (v & 1)) event("lpi cpu");
  }

  // ----------------------------------------------------------------------------------------------------------- the SMMU
  void smmuInit()
  {
    R(kSmmu + vsmmu::kIdr0) = 1u << 30 | 1u << 14 | 100;
    R(kSmmu + vsmmu::kIdr1) = 0x60000053;
    R(kSmmu + vsmmu::kIdr2) = 1u << 12 | 2u << 4;
    for (unsigned g = 0; g < 100; ++g) R(kSmmu + vsmmu::s2crOffset(g)) = 0x0300006e; // observed invalid free baseline
    R(kSmmu + vsmmu::smrOffset(0)) = 0x80000800;
    R(kSmmu + vsmmu::s2crOffset(0)) = 2;
    R(kSmmu + vsmmu::smrOffset(1)) = 0x80000060;
    R(kSmmu + vsmmu::s2crOffset(1)) = 1u << 16;
    R(kSmmu + vsmmu::smrOffset(3)) = 0x80011400;
    R(kSmmu + vsmmu::s2crOffset(3)) = 2;
    R(kSmmu + (128 + 2) * 4096) = 1;    // bank 2 translates (someone's)
    R(kSmmu + (128 + 81) * 4096) = 1;   // bank 81 translates, no group yet (another kext's)
    R(kSmmu + vsmmu::cbarOffset(80)) = 0; // observed unsupported TYPE0, must never be restored
    R(kSmmu + (128 + 80) * 4096 + vsmmu::kFsr) = 0x400; // Format=2, no valid fault
    for (unsigned b : {2u, 81u}) {
      R(kSmmu + vsmmu::cbarOffset(b)) = vsmmu::kCbarStage1;
      R(kSmmu + (128 + b) * 4096 + vsmmu::kTtbr0Hi) = b << 16;
      R(kSmmu + (128 + b) * 4096 + vsmmu::kTtbr1Hi) = b << 16;
    }
    R(kSmmu + vsmmu::cba2rOffset(80)) = 0;
    groupsFound = snapshotSmmu();
  }
  std::map<uint64_t, uint32_t> groupsFound;
  std::map<uint64_t, uint32_t> snapshotSmmu()
  {
    std::map<uint64_t, uint32_t> s;
    for (unsigned g = 0; g < 100; ++g) {
      s[vsmmu::smrOffset(g)] = R(kSmmu + vsmmu::smrOffset(g));
      s[vsmmu::s2crOffset(g)] = R(kSmmu + vsmmu::s2crOffset(g));
    }
    for (unsigned b = 0; b < 83; ++b) {
      s[vsmmu::cbarOffset(b)] = R(kSmmu + vsmmu::cbarOffset(b));
      s[vsmmu::cba2rOffset(b)] = R(kSmmu + vsmmu::cba2rOffset(b));
      s[(128 + b) * 4096] = R(kSmmu + (128 + b) * 4096) & 1;
    }
    return s;
  }
  uint32_t smmuRd(uint32_t o)
  {
    if ((o & 0xfff) == vsmmu::kTlbStatus && o >= 128 * 4096) return f.tlbStuck ? 1 : 0;
    if (o == vsmmu::kTlbGstatus) return 0;
    return R(kSmmu + o);
  }
  void smmuWr(uint32_t o, uint32_t v)
  {
    ++smmuWrites;
    if (!ctrlOn() || !codecOn() || mm1 != kBcmMm1On) violation("SMMU write/TLB without video power and NoC");
    if (o >= 0x1000 && o < 0x1000 + 4 * 83 && ((v >> 16) & 3) != 1) violation("unsupported CBAR type restored");
    if (o >= 0xc00 && o < 0xc00 + 4 * 100) {
      if (!vsmmu::s2crRestorable(v, 83)) violation("illegal S2CR bank restored");
      if (f.faultIgnored && v == vsmmu::kS2crFault) return; // trapped FAULT write leaves legal translate
    }
    if (o >= 0x800 && o < 0x800 + 4 * 100 && !(v & 0x80000000u)) {
      event("smmu route-off");
      if (f.releaseSmrStuck) return;
    }
    if (o == vsmmu::kTlbGsync) event("smmu global-sync");
    if (o >= 128 * 4096 && (o & 0xfff) == vsmmu::kTlbSync) event("smmu bank-sync");
    if (o >= 128 * 4096 && (o & 0xfff) == vsmmu::kSctlr) {
      if (v & 1) event("smmu bank-on");
      v &= ~(1u << 12); // hardware keeps ASIDPNE at zero
      if (f.s1BadSctlr) v &= ~4u;
    }
    if (o >= 128 * 4096 && (o & 0xfff) == vsmmu::kTcr2) v |= 0x60; // observed TBI0/1 readback
    if (o >= 128 * 4096 && (o & 0xfff) == vsmmu::kTcr && f.s1BadTcr) v ^= 1;

    if (!v && (o == vsmmu::kTlbiAllNsnh || o == vsmmu::kTlbGsync || (o >= 128 * 4096 && ((o & 0xfff) == vsmmu::kTlbiAll ||
                                                                                         (o & 0xfff) == vsmmu::kTlbSync))))
      violation("an SMMU TLB register written with 0 (the trap path needs a non-zero value)");
    if (o >= 0x800 && o < 0x800 + 4 * 100 && (v & 0x80000000u)) {
      const unsigned g = (o - 0x800) / 4;
      const uint32_t s2cr = R(kSmmu + vsmmu::s2crOffset(g));
      const unsigned b = s2cr & 0xff;
      if (((s2cr >> 16) & 3) == 0 && !(R(kSmmu + (128 + b) * 4096) & 1)) violation("an SMR made valid before its bank translates");
      event("smr valid " + std::to_string(v & 0x7fff));
    }
    if ((o & 0xfff) == vsmmu::kFsr && o >= 128 * 4096) {
      R(kSmmu + o) &= ~v;   // write one to clear
      return;
    }
    R(kSmmu + o) = v;
  }
  // The SMMU's translation of a video stream's access, as the hardware walks our bank's table.
  bool translate(uint16_t sid, uint32_t iova, uint64_t *pa)
  {
    for (unsigned g = 0; g < 100; ++g) {
      const uint32_t smr = R(kSmmu + vsmmu::smrOffset(g));
      if (!(smr & 0x80000000u) || !vsmmu::covers(smr, sid)) continue;
      const uint32_t s2cr = R(kSmmu + vsmmu::s2crOffset(g)), type = (s2cr >> 16) & 3, b = s2cr & 0xff;
      if (type == 1) {
        *pa = iova;
        return true;
      }
      if (type != 0) return false;
      const uint32_t cb = (128 + b) * 4096;
      if (!(R(kSmmu + cb) & 1)) {
        *pa = iova;
        return true;
      }
      auto faultAt = [&](uint32_t bit) {
        R(kSmmu + cb + vsmmu::kFsr) |= bit;
        R(kSmmu + cb + vsmmu::kFarLo) = iova;
        return false;
      };
      if (f.sepFaults && ((R(kSmmu + cb + vsmmu::kTcr2) >> 15) & 7) != 7 && (iova >> 31)) return faultAt(1u << 1);
      if ((R(kSmmu + cb + vsmmu::kTcr) & 0x3f) != 32) return faultAt(1u << 1);
      const uint64_t ttbr = (uint64_t(R(kSmmu + cb + vsmmu::kTtbr0Hi) & 0xffff) << 32) | R(kSmmu + cb + vsmmu::kTtbr0Lo);
      uint64_t d = phys64(ttbr + 8 * (iova >> 30));
      if ((d & 3) != 3) return faultAt(1u << 1);
      d = phys64((d & vsmmu::kOutMask) + 8 * ((iova >> 21) & 511));
      if ((d & 3) != 3) return faultAt(1u << 1);
      d = phys64((d & vsmmu::kOutMask) + 8 * ((iova >> 12) & 511));
      if ((d & 3) != 3) return faultAt(1u << 1);
      if (!(d & vsmmu::kAf)) return faultAt(1u << 2);
      if (((d >> 2) & 7) != 1 || ((d >> 6) & 3) != 1 || ((d >> 8) & 3) != 3) return faultAt(1u << 3);   // attribute 1 (WB-RWA), RW, ISH
      *pa = (d & vsmmu::kOutMask) | (iova & 0xfff);
      return true;
    }
    return false;
  }

  // ------------------------------------------------------------------------------------------ physical memory, DMA, the core's view
  std::map<uint64_t, uint8_t *> phys;   // 4 KiB page -> host bytes
  std::vector<uint8_t> uc, scratchPage;
  std::vector<uint64_t> tableMem;
  uint8_t *physPtr(uint64_t pa)
  {
    auto it = phys.find(pa & ~0xfffull);
    return it == phys.end() ? nullptr : it->second + (pa & 0xfff);
  }
  uint64_t phys64(uint64_t pa)
  {
    uint8_t *p = physPtr(pa);
    uint64_t v = 0;
    if (p) std::memcpy(&v, p, 8);
    return v;
  }
  // The memory the driver reserves for the core at its start and never gives back.
  void dmaReserve(Dma &d)
  {
    uc.assign(kUcBytes, 0);
    scratchPage.assign(4096, 0);
    const unsigned tablePages = vsmmu::kMaxSessionTablePages;
    tableMem.assign(tablePages * 512, 0x5a5a5a5a5a5a5a5aull);
    for (unsigned i = 0; i < vsmmu::kUcPages; ++i) {
      d.pages[i] = 0x8d0000000ull + uint64_t((i * 389u) % 773u) * 0x1000;   // scattered, unique
      phys[d.pages[i]] = uc.data() + 4096 * i;
    }
    d.scratch = 0x8e0000000ull;
    phys[d.scratch] = scratchPage.data();
    d.tablesPa = 0x8e1000000ull;
    for (unsigned i = 0; i < tablePages; ++i) phys[d.tablesPa + 4096 * i] = reinterpret_cast<uint8_t *>(tableMem.data()) + 4096 * i;
    d.tables = tableMem.data();
    d.uc = reinterpret_cast<volatile uint32_t *>(uc.data());
  }
  // Every session's arena: scattered pages of its own physical range.
  struct ModelArena {
    std::vector<uint64_t> pa;
    std::vector<uint8_t> bytes;
  };
  std::vector<std::unique_ptr<ModelArena>> arenas;
  uint64_t nextArenaPa = 0x900000000ull;
  bool dmaAllocArena(const Dma &, Arena &a, uint32_t arenaBytes)
  {
    if (f.dmaFail || a.cpu || !arenaBytes || arenaBytes > session::kArenaBytes) return false;
    if (arenas.empty()) nextArenaPa = 0x900000000ull;
    auto m = std::make_unique<ModelArena>();
    const unsigned arenaPages = arenaBytes / 4096;
    m->pa.assign(arenaPages, 0);
    m->bytes.assign(arenaBytes, 0);
    for (unsigned i = 0; i < arenaPages; ++i) {
      m->pa[i] = nextArenaPa + uint64_t((i * 7907u) % arenaPages) * 4096;
      phys[m->pa[i]] = m->bytes.data() + 4096 * i;
    }
    nextArenaPa += arenaBytes;
    a.owner = m.get();
    a.cpu = m->bytes.data();
    a.pages = m->pa.data();
    a.bytes = arenaBytes;
    arenas.push_back(std::move(m));
    return true;
  }
  void dmaFreeArena(Arena &a)
  {
    for (auto it = arenas.begin(); it != arenas.end(); ++it)
      if (it->get() == a.owner) {
        for (uint64_t pa : (*it)->pa) phys.erase(pa);
        arenas.erase(it);
        break;
      }
    a = Arena{};
  }
  bool dmaRd(uint16_t sid, uint32_t iova, uint32_t *v)
  {
    uint64_t pa = 0;
    if (!translate(sid, iova, &pa)) return false;
    uint8_t *p = physPtr(pa);
    if (!p) {
      violation("the core read %#x -> pa %#llx: not memory of ours", iova, (unsigned long long)pa);
      return false;
    }
    std::memcpy(v, p, 4);
    return true;
  }
  bool dmaWr(uint16_t sid, uint32_t iova, uint32_t v)
  {
    uint64_t pa = 0;
    if (!translate(sid, iova, &pa)) return false;
    uint8_t *p = physPtr(pa);
    if (!p) {
      violation("the core wrote %#x -> pa %#llx: not memory of ours", iova, (unsigned long long)pa);
      return false;
    }
    std::memcpy(p, &v, 4);
    return true;
  }

  // ------------------------------------------------------------------------------------------------------------ the firmware
  struct Fw {
    bool authed = false, suspended = false, hfiUp = false, pcReady = false, idle = false, wfi = false;
    uint32_t ucError = 0, session = 0;
    unsigned boots = 0, inits = 0, versions = 0, ifpcs = 0, pcPreps = 0, services = 0;
    uint32_t ubwc[7] = {};
    std::vector<uint32_t> headerIds, packetIds;
    uint32_t replyId = 0;
  } fw;
  uint32_t ctrlStatus()
  {
    if (!fw.hfiUp) return fw.ucError;
    return kCtrlStatusInitDone | (fw.idle ? kCtrlStatusIdle : 0) | (fw.pcReady ? kCtrlStatusPcReady : 0);
  }
  uint32_t qtbl() { return R(kIris + kQtblAddr); }
  bool ucRight()
  {
    const uint32_t t = qtbl();
    if (R(kIris + kUcRegionAddr) != t || (t & (kUcRegionAlign - 1)) || R(kIris + kUcRegionSize) != kUcRegionBytes ||
        R(kIris + kQtblInfo) != 1 || R(kIris + kWrapperSpare0) != 1 || R(kIris + kSfrAddr) != t + kSfrOffset + 1)
      return false;
    uint32_t v = 0;
    const struct {
      uint32_t off, want;
    } words[] = {{hfi::kTblSize, 456}, {hfi::kTblQhdr0Offset, 288}, {hfi::kTblQhdrSize, 56}, {hfi::kTblNumQ, 3}, {hfi::kTblNumActiveQ, 3},
                 {kSfrOffset, kSfrBytes}};
    for (const auto &w : words)
      if (!dmaRd(kStreamFirst, t + w.off, &v) || v != w.want) return false;
    for (unsigned q = 0; q < 3; ++q) {
      const uint32_t h = t + hfi::qhdr(q);
      const struct {
        uint32_t off, want;
      } qw[] = {{hfi::kQStatus, 1}, {hfi::kQStart, t + hfi::qbase(q)}, {hfi::kQType, q | 0x0101u << 16}, {hfi::kQSize, kHfiQueueBytes / 4},
                {hfi::kQPktSize, 0}};
      for (const auto &w : qw)
        if (!dmaRd(kStreamFirst, h + w.off, &v) || v != w.want) return false;
    }
    return true;
  }
  void fwBoot()
  {
    ++fw.boots;
    event("ctrl init");
    if (!fw.authed || fw.suspended || f.fwNoBoot) {
      fw.ucError = 0;
      return;
    }
    if (f.fwBadUc || !ucRight()) {
      fw.ucError = kCtrlStatusErrorUcRegion;
      return;
    }
    fw.hfiUp = true;
    fw.idle = fw.wfi = true;
    fw.pcReady = false;
  }
  // The firmware's side of a queue (variable-size packets in words, wrapping), through the SMMU.
  bool qRead(unsigned q, std::vector<uint32_t> &out)
  {
    const uint32_t h = qtbl() + hfi::qhdr(q), base = qtbl() + hfi::qbase(q);
    uint32_t w = 0, rd = 0, size = 0;
    if (!dmaRd(kStreamFirst, h + hfi::kQWrite, &w) || !dmaRd(kStreamFirst, h + hfi::kQRead, &rd) || w == rd) return false;
    if (!dmaRd(kStreamFirst, base + 4 * rd, &size) || !size || size > 4096) return false;
    out.assign(size / 4, 0);
    for (uint32_t i = 0; i < size / 4; ++i) dmaRd(kStreamFirst, base + 4 * ((rd + i) % (kHfiQueueBytes / 4)), &out[i]);
    dmaWr(kStreamSecond, h + hfi::kQRead, (rd + size / 4) % (kHfiQueueBytes / 4));
    return true;
  }
  void qWrite(unsigned q, const std::vector<uint32_t> &msg)
  {
    const uint32_t h = qtbl() + hfi::qhdr(q), base = qtbl() + hfi::qbase(q);
    uint32_t w = 0;
    if (!dmaRd(kStreamFirst, h + hfi::kQWrite, &w)) return;
    for (size_t i = 0; i < msg.size(); ++i) dmaWr(kStreamSecond, base + 4 * ((w + i) % (kHfiQueueBytes / 4)), msg[i]);
    dmaWr(kStreamSecond, h + hfi::kQWrite, uint32_t((w + msg.size()) % (kHfiQueueBytes / 4)));
  }
  void reply(uint32_t type, uint32_t flags, const std::vector<uint32_t> &payload)
  {
    std::vector<uint32_t> m = {uint32_t(64 + 4 * payload.size()), 0, fw.replyId++, 0, 0, 0, 0, 1,
                               uint32_t(32 + 4 * payload.size()), type, flags, 0, 0, 0, 0, 0};
    m.insert(m.end(), payload.begin(), payload.end());
    qWrite(hfi::kMsgq, m);
  }
  void debugLine(const char *text)
  {
    std::vector<uint8_t> b(16 + 1 + std::strlen(text) + 1, 0);
    std::memcpy(b.data() + 17, text, std::strlen(text));
    while (b.size() % 4) b.push_back(0);
    std::vector<uint32_t> m(b.size() / 4);
    std::memcpy(m.data(), b.data(), b.size());
    m[0] = uint32_t(b.size());
    qWrite(hfi::kDbgq, m);
  }
  void fwService()
  {
    if (!fw.hfiUp || f.fwNoReply) return;
    ++fw.services;
    std::vector<uint32_t> msg;
    while (qRead(hfi::kCmdq, msg)) {
      if (msg[1] && msg[1] != fw.session) violation("a host message with a session before any session");
      fw.headerIds.push_back(msg[2]);
      uint32_t at = 8;
      for (uint32_t i = 0; i < msg[7] && at < msg.size(); ++i) {
        const uint32_t *p = msg.data() + at, size = p[0], type = p[1], flags = p[2];
        fw.packetIds.push_back(p[5]);
        if (type == session::Open) fw.session = p[8];
        else if (type == kHfiCmdInit) {
          ++fw.inits;
          if (p[8] != kHfiArchLx || flags != (kHfiHostResponse | kHfiHostIntr | kHfiHostNonDiscardable) || size != 36)
            violation("a malformed INIT packet");
          debugLine("VIDEO: system init");
          if (f.fwSysError) reply(0x05000001, kHfiFwSystemError, {});
          else reply(kHfiCmdInit, f.fwInitFail ? 0 : kHfiFwSuccess, {});
        } else if (type >= kHfiPropUbwcMaxChannels && type <= kHfiPropUbwcBankSpreading) {
          fw.ubwc[type - kHfiPropUbwcMaxChannels] = p[8];
        } else if (type == kHfiPropImageVersion) {
          ++fw.versions;
          if (!(flags & kHfiHostGetProperty) || size != 32) violation("a malformed IMAGE_VERSION get-property");
          if (!f.fwNoVersion) {
            char text[kHfiVersionChars] = "video-firmware.vpu35.model";
            text[30] = 0;   // NULs inside become spaces
            text[31] = 'x';
            std::vector<uint32_t> payload(kHfiVersionChars / 4);
            std::memcpy(payload.data(), text, kHfiVersionChars);
            reply(kHfiPropImageVersion, kHfiFwSuccess, payload);
          }
        } else if (type == kHfiPropIntraFramePc) {
          ++fw.ifpcs;
        } else if (type == kHfiCmdPowerCollapse) {
          ++fw.pcPreps;
          fw.pcReady = true;
        }
        at += size / 4;
      }
    }
    fw.idle = fw.wfi = !f.fwNotIdle;
  }

  // --------------------------------------------------------------------------------------------- the firmware file, the secure world
  std::vector<uint8_t> image, carve, meta;
  unsigned releases = 0, metaFrees = 0;
  bool carveMapped = false;
  int depth = 0, maxDepth = 0;
  std::vector<std::pair<std::string, int>> calls;
  int fwRead(const uint8_t **bytes, uint64_t *size)
  {
    if (f.noFile) return 2;
    *bytes = image.data();
    *size = image.size();
    return 0;
  }
  void fwRelease() { ++releases; }
  void sha256(const uint8_t *p, uint64_t n, uint8_t out[32]) { ::sha256(p, n, out); }
  uint8_t *fwMetadata(uint64_t bytes, uint64_t *pa)
  {
    meta.assign(bytes, 0xee);
    *pa = 0x8f0000000ull;
    return meta.data();
  }
  void fwMetadataFree() { ++metaFrees; }
  volatile uint8_t *carveoutMap(uint64_t pa, uint64_t bytes)
  {
    if (pa != kCarveout || bytes > kCarveoutBytes) violation("a carveout mapping outside video@9c300000");
    carveMapped = true;
    return carve.data();
  }
  void carveoutUnmap() { carveMapped = false; }
  void scmHold(bool take)
  {
    depth += take ? 1 : -1;
    if (depth < 0) violation("the secure-call lock given back without a hold");
    if (depth > maxDepth) maxDepth = depth;
    event(take ? "scm take" : "scm give");
  }
  int call(const char *name)
  {
    calls.push_back({name, depth});
    event(std::string("scm ") + name);
    return f.scmFail == name ? 1 : 0;
  }
  bool metaRight() const
  {
    const ImageSpec s;
    const std::vector<uint8_t> img = makeImage(s);
    if (meta.size() != 212 + 0x100) return false;
    return std::memcmp(meta.data(), img.data(), 212) == 0 && std::memcmp(meta.data() + 212, img.data() + 0x2000, 0x100) == 0;
  }
  bool carveRight() const
  {
    for (uint32_t i = 0; i < 0x800; ++i)
      if (carve[i] != image[0x1000 + i]) return false;
    for (uint32_t i = 0; i < 0x400; ++i)
      if (carve[0x1000 + i] != image[0x1800 + i]) return false;
    for (uint32_t i = 0x1400; i < 0x3000; ++i)
      if (carve[i]) return false;
    for (uint32_t i = 0x100000; i < 0x101000; ++i)
      if (carve[i]) return false;
    return carve[0x800] == 0xaa;   // not part of any segment: untouched
  }
  int scmPasInit(uint64_t pa)
  {
    if (pa != 0x8f0000000ull || !metaRight()) violation("init_image with the wrong metadata");
    if (!codecOn()) violation("PAS with the core unpowered");
    return call("init");
  }
  int scmPasMemSetup(uint64_t pa, uint64_t bytes)
  {
    if (pa != kCarveout || bytes != 0x101000) violation("mem_setup with %#llx + %#llx", (unsigned long long)pa, (unsigned long long)bytes);
    return call("memsetup");
  }
  int scmPasAuth()
  {
    if (!carveRight()) violation("auth_and_reset with the carveout not as the image says");
    if (carveMapped) violation("auth_and_reset with the carveout still mapped");
    const int rc = call("auth");
    if (!rc) fw.authed = true;
    return rc;
  }
  int scmMpVideoVar(uint32_t a, uint32_t b, uint32_t c, uint32_t d)
  {
    if (a != 0 || b != 0x25800000 || c != 0x01000000 || d != 0x24800000) violation("MP_VIDEO_VAR with other ranges");
    if (!fw.authed) violation("MP_VIDEO_VAR before auth_and_reset");
    return call("mpvideovar");
  }
  int scmPasShutdown()
  {
    if (!codecOn()) violation("PAS shutdown with the core unpowered");
    const int rc = call("shutdown");
    if (!rc) { fw.authed = false; fw.hfiUp = false; }
    return rc;
  }
  int scmRemoteState(uint32_t s)
  {
    if (s == 0) {
      if (!fw.pcReady) violation("SET_REMOTE_STATE(0) before PC_READY");
      fw.suspended = true;
    } else {
      fw.suspended = false;
    }
    return call(s ? "remote1" : "remote0");
  }

  // ------------------------------------------------------------------------------------------------------------- dispatch
  uint32_t rd(uint64_t pa)
  {
    ++reads;
    if (in(pa, kGcc, 0x200000)) return gccRd(uint32_t(pa - kGcc));
    if (in(pa, kVideoCc, kVideoCcBytes)) {
      if (!vccOk()) violation("VIDEO_CC +%#x read with its rails or GCC's video AHB off", uint32_t(pa - kVideoCc));
      return ccRd(uint32_t(pa - kVideoCc));
    }
    if (in(pa, kIris, kIrisBytes)) {
      const uint32_t o = uint32_t(pa - kIris);
      if (o == kCpuIcSoftInt || o == kCpuCsA2hSoftIntClr) violation("an acting register read");
      if (o < 0xa0000 ? !codecOn() : !ctrlOn()) violation("core +%#x read with its domain off", o);
      return irisRd(o);
    }
    if (in(pa, kSmmu, kSmmuBytes)) return smmuRd(uint32_t(pa - kSmmu));
    violation("a read of %#llx", (unsigned long long)pa);
    return 0;
  }
  void wr(uint64_t pa, uint32_t v)
  {
    ++writes;
    if (in(pa, kGcc, 0x200000)) return gccWr(uint32_t(pa - kGcc), v);
    if (in(pa, kVideoCc, kVideoCcBytes)) {
      if (!vccOk()) violation("VIDEO_CC +%#x written with its rails or GCC's video AHB off", uint32_t(pa - kVideoCc));
      return ccWr(uint32_t(pa - kVideoCc), v);
    }
    if (in(pa, kIris, kIrisBytes)) {
      const uint32_t o = uint32_t(pa - kIris);
      if (o < 0xa0000 ? !codecOn() : !ctrlOn()) violation("core +%#x written with its domain off", o);
      return irisWr(o, v);
    }
    if (in(pa, kSmmu, kSmmuBytes)) return smmuWr(uint32_t(pa - kSmmu), v);
    violation("a write to %#llx", (unsigned long long)pa);
  }

  // Everything back off: what every failure must leave.
  bool allOff()
  {
    const bool clocks = !(R(kVideoCc + kCcMvs0cClk) & 1) && !(R(kVideoCc + kCcMvs0cFreerun) & 1) && !(R(kVideoCc + kCcMvs0Clk) & 1) &&
                        !(R(kVideoCc + kCcMvs0Freerun) & 1) && !gccEn(kGccVideoAxi0) && !gccEn(kGccVideoAxi1);
    const bool pll = R(kVideoCc + kCcPll0 + kPllOpmode) == kPllStandby && !(R(kVideoCc + kCcPll0) & kPllOutctrl);
    return !mvs0cOn() && !mvs0On() && clocks && pll && mxc == 0 && mm1 != kBcmMm1On && depth == 0;
  }
};

// The pin of the synthetic image (Firmware::pinBytes/pinSha), set for every run.
struct Pin {
  uint8_t sha[32];
  uint64_t bytes;
};
static Pin pinOf(const std::vector<uint8_t> &img)
{
  Pin p;
  sha256(img.data(), img.size(), p.sha);
  p.bytes = img.size();
  return p;
}

struct Run {
  std::unique_ptr<Model> m = std::make_unique<Model>();
  std::unique_ptr<Bringup<Model>> b = std::make_unique<Bringup<Model>>(*m);
  Pin pin = pinOf(m->image);
  Run()
  {
    b->firmware.pinBytes = pin.bytes;
    b->firmware.pinSha = pin.sha;
    m->dmaReserve(b->dma);
    b->dmaHeld = true;
  }
  int go() { return b->run(); }
};

static void quiet(const Model &m, const char *what)
{
  if (!m.violations.empty()) {
    std::printf("  %s: %zu violation(s), first: %s\n", what, m.violations.size(), m.violations[0].c_str());
    ++failures;
  }
}

// ======================================================================================================================== power
// One start and one stop: the rails before VIDEO_CC, MVS0C before its clocks, PLL0 before the RCG switch, MVS0C before MVS0; back, the
// codec off before the controller, the resets after the controller's GDSC, MM1 off before the rails go down.
static void testPowerOrder()
{
  Run x;
  Model &m = *x.m;
  CHECK(x.go() == kOk && x.b->votes.requests == 2);
  CHECK(m.R(kVideoCc + kCcMvs0Rcg + 4) != kRcgCfgXo && m.pcalDone);
  CHECK(x.b->teardown() == kOk && m.allOff() && x.b->votes.requests == 4);
  quiet(m, "a start and a stop");
  // MXC up and down, MM1 on and off, MMCX sent once at the display's floor and never lowered.
  CHECK(m.count("vote mxc 4") == 1 && m.count("vote mxc 0") == 1 && m.count("mm1 on") == 1 && m.count("mm1 off") == 1);
  CHECK(m.count("vote mmcx 8") == 1 && m.mmcx == kMmcxNomL1);
  CHECK(m.first("vote mxc 4") < m.first("gdsc mvs0c on"));
  CHECK(m.first("gdsc mvs0c on") < m.first("rcg pll0") && m.first("rcg pll0") < m.first("branch 32860 on"));
  CHECK(m.first("gdsc mvs0c on") < m.first("gdsc mvs0 on"));
  CHECK(m.first("gdsc mvs0 off") < m.first("gdsc mvs0c off"));
  CHECK(m.first("gdsc mvs0c off") < m.first("reset axi0") && m.first("reset vcodec0") > m.first("gdsc mvs0c off"));
  CHECK(m.first("lpi mvp") < m.first("gdsc mvs0 off") && m.first("lpi cpu") < m.first("gdsc mvs0c off"));
  CHECK(m.first("mm1 off") < m.first("vote mxc 0"));
  CHECK(m.first("rcg xo") > m.first("gdsc mvs0 off") && m.first("rcg xo") < m.first("gdsc mvs0c off"));
  CHECK(m.count("reset axi0") == 1 && m.count("reset axi1") == 1 && m.count("reset core") == 1 && m.count("reset vcodec0") == 1);
  CHECK(m.R(kVideoCc + kCcMvs0Rcg + 4) == kRcgCfgXo);
}

static void testAhbOff()
{
  Run x;
  x.m->coldAhbOff();
  CHECK(x.go() == kOk && x.b->teardown() == kOk);
  quiet(*x.m, "GCC's video AHB off at first");
  CHECK(x.b->pst.gccAhbOn && x.m->gccEn(kGccVideoAhb));   // turned on and left on, as Linux does
}

static void testPowerFaults()
{
  struct Case {
    const char *name;
    void (*set)(Faults &);
    int error, step;
  } cases[] = {
      {"rails refused", [](Faults &f) { f.rpmhFails = true; }, kErrRpmh, kStepRails},
      {"controller GDSC stuck", [](Faults &f) { f.gdscStuck = true; }, kErrGdsc, kStepCtrlGdsc},
      {"PLL0 no lock", [](Faults &f) { f.pllNoLock = true; }, kErrPll, kStepCtrlClocks},
      {"RCG update stuck", [](Faults &f) { f.rcgStuck = true; }, kErrRcg, kStepCtrlClocks},
      {"mvs0 divider", [](Faults &f) { f.wrongDivider = true; }, kErrDivider, kStepCtrlClocks},
      {"branch stuck", [](Faults &f) { f.branchStuck = true; }, kErrBranch, kStepCtrlClocks},
      {"codec GDSC stuck", [](Faults &f) { f.codecGdscStuck = true; }, kErrGdsc, kStepCodecGdsc},
  };
  for (const Case &c : cases) {
    Run x;
    c.set(x.m->f);
    const int rc = x.go();
    if (rc != c.error || x.b->rep.failedStep != c.step)
      std::printf("  case %s: rc %d (%s) step %d\n", c.name, rc, errorName(rc), x.b->rep.failedStep);
    CHECK(rc == c.error && x.b->rep.failedStep == c.step);
    CHECK(x.m->allOff());
    if (x.m->f.rpmhFails) CHECK(x.m->mxc == 0);
    quiet(*x.m, c.name);
  }
}

// MVS0 found hardware-controlled with SW_COLLAPSE clear: VIDEO_CC's set-up takes it out of hardware control, as Linux's gdsc_init
// does, which leaves it requested on; a failure before the codec's own step still collapses it.
static void testFoundRequestedOn()
{
  for (bool fail : {false, true}) {
    Run x;
    x.m->R(kVideoCc + kCcMvs0Gdsc) = kGdscHwControl | 0x00222000;
    x.m->f.pllNoLock = fail;
    CHECK(x.go() == (fail ? kErrPll : kOk));
    if (!fail) CHECK(x.b->teardown() == kOk);
    CHECK(!x.m->mvs0On() && x.m->allOff());
    quiet(*x.m, "MVS0 found requested on");
  }
}

// PLL0 found running at another rate: its configuration is kept (as Linux does), so the power-on refuses it at step 15.
static void testPllFoundRunning()
{
  Run x;
  const uint64_t p = kVideoCc + kCcPll0;
  x.m->R(p) = kPllOutctrl | kPllResetN;
  x.m->R(p + kPllOpmode) = kPllRun;
  x.m->R(p + kPllUserCtl) = kPllOutMask;
  x.m->R(p + kPllL) = 0x30;
  x.m->R(p + kPllAlpha) = 0;
  x.m->pcalDone = true;   // a PLL that runs has calibrated
  CHECK(x.go() == kErrPll && x.b->rep.failedStep == kStepCtrlClocks);
  CHECK(x.m->logged("not Linux's 720 MHz configuration: refused"));
  CHECK(!x.m->mvs0cOn() && !x.m->mvs0On() && x.m->mxc == 0 && x.m->mm1 != kBcmMm1On);
}

static void testOffWarnings()
{
  for (int which = 0; which < 3; ++which) {
    Run x;
    CHECK(x.go() == kOk);
    if (which == 0) x.m->f.lpiDeny = true;
    if (which == 1) x.m->f.notIdle = true;
    if (which == 2) x.m->f.cpuLpiStuck = true;
    CHECK(x.b->teardown() == kOk);   // Linux goes on past these; so do we: the power-off completes
    CHECK(x.b->pst.offWarnings >= 1 && x.m->allOff());
    if (which == 2) {   // the request is withdrawn, or the next power-on would find it
      CHECK(x.m->count("lpi cpu") == 1 && (x.m->R(kIris + kCpuNocLpiCtl) & kLpiReq) == 0);
      CHECK(x.m->logged("power-off: CPU NoC request readback 00000000 after timeout (cycle-safe)"));
    }
    quiet(*x.m, "off-side warnings");
  }
}

// The shared votes (package/include/Sm8750MmVotes.h) with the camera as the other client: the camera already holds MXC at low_svs
// (hlvl 3), MMCX at the floor (hlvl 8) and MM1 on. The video core raises MXC to svs and, at its power-off, gives MXC back to the
// camera's level instead of 0 and leaves MM1 on: its release never drops the camera's need. Then the camera's own
// release (as Sm8750Camera makes it) takes MXC to 0 and MM1 off.
static void testSharedVotes()
{
  Run x;
  Model &m = *x.m;
  volatile uint32_t *w = m.mmWords();
  w[sm8750_mm_need_index(SM8750_MM_MXC, SM8750_MM_CAMERA)] = 0x40;
  w[sm8750_mm_need_index(SM8750_MM_MMCX, SM8750_MM_CAMERA)] = 0x40;
  w[sm8750_mm_need_index(SM8750_MM_MM1, SM8750_MM_CAMERA)] = SM8750_MM_BCM_ON;
  w[sm8750_mm_floor_index(SM8750_MM_MMCX)] = kVlvlNomL1;
  w[sm8750_mm_sent_index(SM8750_MM_MXC)] = 3;
  w[sm8750_mm_sent_index(SM8750_MM_MMCX)] = 8;
  w[sm8750_mm_sent_index(SM8750_MM_MM1)] = SM8750_MM_BCM_ON;
  w[SM8750_MM_SENT_VALID] = SM8750_MM_ALL;
  m.mxc = 3;
  m.mm1 = kBcmMm1On;
  CHECK(x.go() == kOk && x.b->teardown() == kOk);
  quiet(m, "the camera's votes");
  CHECK(m.count("vote mxc 4") == 1 && m.count("vote mxc 3") == 1 && m.count("vote mxc 0") == 0);
  CHECK(m.count("mm1 on") == 0 && m.count("mm1 off") == 0 && m.mm1 == kBcmMm1On && m.mxc == 3);
  CHECK(m.count("vote mmcx 8") == 0 && m.mmcx == kMmcxNomL1);
  CHECK(x.b->votes.requests == 2);   // MXC up, MXC back to the camera's level; MM1 needed by the camera throughout
  CHECK(sm8750_mm_need(&x.b->votes.mm, SM8750_MM_MXC, SM8750_MM_VIDEO) == 0 && w[sm8750_mm_sent_index(SM8750_MM_MXC)] == 3);
  // The camera's release through the same words (its kext's half, simulated with the video model's DRV-2 as the transport).
  struct Cam {
    Model *m;
    static uint32_t addr(void *, unsigned r) { return r == SM8750_MM_MXC ? kAddrMxc : r == SM8750_MM_MMCX ? kAddrMmcx : kAddrMm1; }
    static int level(void *, unsigned, uint32_t vlvl, uint32_t *h)
    {
      *h = vlvl == 0 ? 0 : vlvl <= 0x40 ? 3 : 8;
      return 0;
    }
    static int send(void *c, const Sm8750MmCmd *cmds, unsigned n)
    {
      for (unsigned i = 0; i < n; ++i) static_cast<Cam *>(c)->m->vote(cmds[i].addr, cmds[i].data);
      return 0;
    }
    static void sleep(void *, uint32_t) {}
  } cam{&m};
  const Sm8750MmVotesOps ops = {&cam, Cam::addr, Cam::level, Cam::send, Cam::sleep, nullptr};
  Sm8750MmVotes c{};
  c.words = w;
  c.lock = m.mmLock();
  c.tag = Sm8750MmTagCamera;
  c.client = SM8750_MM_CAMERA;
  c.floor[SM8750_MM_MMCX] = kVlvlNomL1;
  c.ops = &ops;
  CHECK(sm8750_mm_votes_bus(&c, 0) == 0 && m.mm1 == kBcmMm1Off);
  CHECK(sm8750_mm_votes_rails(&c, 0, 0) == 0 && m.mxc == 0 && m.mmcx == kMmcxNomL1);
  CHECK(m.allOff() && *m.mmLock() == 0);
  quiet(m, "the camera's release");
}

static void testNoCmdDb()
{
  Run x;
  x.m->f.noCmdDb = true;
  CHECK(x.go() == kErrRpmh && x.m->writes == 0);
  Run y;
  y.m->cmddb = makeCmdDb(false);
  CHECK(y.go() == kErrRpmh && y.m->writes == 0 && y.b->res.missing && std::strcmp(y.b->res.missing, "mmcx.lvl") == 0);
}

// ================================================================================================================= the firmware
static void testSecureCalls()
{
  CHECK(kPasId == 9 && kPasId != 1 && kPasId != 13 && kPasId != 36);
  CHECK(kCarveout == 0x9c300000 && kCarveoutBytes == 0x800000);
  Run x;
  CHECK(x.go() == kOk && x.b->teardown() == kOk);
  quiet(*x.m, "the secure calls");
  // init, mem_setup, auth, MP_VIDEO_VAR under one hold of the secure-call lock; the shutdown a call of its own, the core still powered.
  Model &m = *x.m;
  const std::vector<std::pair<std::string, int>> want = {{"init", 1}, {"memsetup", 1}, {"auth", 1}, {"mpvideovar", 1}, {"shutdown", 0}};
  CHECK(m.calls == want);
  CHECK(m.maxDepth == 1 && m.count("scm take") == 1 && m.count("scm give") == 1);
  CHECK(m.last("scm shutdown") < m.last("gdsc mvs0 off"));
  CHECK(m.releases == 1 && m.metaFrees == 1 && !m.fw.authed);
}

static void testFirmwareRefusals()
{
  {   // the pin: another file is refused before any secure call
    Run x;
    x.b->firmware.pinBytes = kFirmwareBytes;
    x.b->firmware.pinSha = kFirmwareSha256;
    CHECK(x.go() == kErrFwPin && x.b->rep.failedStep == kStepFwPin);
    CHECK(x.m->calls.empty() && x.m->allOff() && x.m->releases == 1);
    CHECK(x.m->logged("NOT the pinned file"));
    quiet(*x.m, "the pin");
  }
  {   // one byte changed: refused
    Run x;
    x.m->image[0x1100] ^= 1;
    CHECK(x.go() == kErrFwPin && x.m->calls.empty());
  }
  for (int kind = 0; kind < 3; ++kind) {   // images that do not parse or do not fit
    Run x;
    ImageSpec s;
    s.noHash = kind == 0;
    s.outside = kind == 1;
    s.notElf = kind == 2;
    x.m->image = makeImage(s);
    x.pin = pinOf(x.m->image);
    x.b->firmware.pinBytes = x.pin.bytes;
    x.b->firmware.pinSha = x.pin.sha;
    CHECK(x.go() == kErrFwImage && x.b->rep.failedStep == kStepFwParse && x.m->calls.empty() && x.m->allOff());
  }
  {
    Run x;
    x.m->f.noFile = true;
    CHECK(x.go() == kErrFwFile && x.b->rep.failedStep == kStepFwFile && x.m->calls.empty() && x.m->allOff());
    CHECK(x.m->logged("/Library/Firmware/Sm8750Video/vpu35_4v.mbn not loaded"));
  }
}

static void testScmFailures()
{
  struct Case {
    const char *call;
    int step;
    bool shutdown;
  } cases[] = {{"init", kStepPasInit, false},   {"memsetup", kStepPasMemSetup, true}, {"auth", kStepPasAuth, true},
               {"mpvideovar", kStepMpVideoVar, true}};
  for (const Case &c : cases) {
    Run x;
    x.m->f.scmFail = c.call;
    const int rc = x.go();
    CHECK(rc == kErrScm && x.b->rep.failedStep == c.step);
    CHECK(x.m->allOff() && x.m->depth == 0);
    CHECK(x.m->count("scm shutdown") == (c.shutdown ? 1u : 0u));
    if (c.shutdown) CHECK(x.m->calls.back().first == "shutdown" && x.m->calls.back().second == 1);   // inside the same hold
    quiet(*x.m, c.call);
  }
}

// ================================================================================================================ the handshake
static void released(Model &m, const vsmmu::Plan &p)
{
  auto want = m.groupsFound;
  for (unsigned g : p.group) {
    CHECK(!(m.R(kSmmu + vsmmu::smrOffset(g)) & 0x80000000u));
    const uint32_t found = want[vsmmu::s2crOffset(g)];
    if (m.R(kSmmu + vsmmu::s2crOffset(g)) != found)
      want[vsmmu::s2crOffset(g)] = vsmmu::s2crRestorable(found, p.banks) ? found : m.f.faultIgnored ? p.bank : vsmmu::kS2crFault;
  }
  if (!vsmmu::cbarRestorable(p.cbarFound, p.idr0) || p.cba2rFound != 1) {
    want[vsmmu::cbarOffset(p.bank)] = vsmmu::kCbarStage1;
    want[vsmmu::cba2rOffset(p.bank)] = 1;
  }
  CHECK(m.snapshotSmmu() == want);
}

static void testHandshake()
{
  Run x;
  const int rc = x.go();
  if (rc) std::printf("  the handshake: %s at %d\n", errorName(rc), x.b->rep.failedStep);
  CHECK(rc == kOk && x.b->firstHfi);
  Model &m = *x.m;
  // The plan: the two highest free groups, the first bank below the top that nobody uses and that does not translate.
  CHECK(x.b->plan.group[0] == 99 && x.b->plan.group[1] == 98 && x.b->plan.bank == 80 && x.b->plan.pasize == 2);
  // The handshake: INIT with the seven UBWC properties of SM8750, IMAGE_VERSION, the version string (NULs as spaces).
  CHECK(m.fw.inits == 1 && m.fw.versions == 1 && m.fw.ifpcs == 1 && m.fw.pcPreps == 0);
  const uint32_t ubwc[7] = {8, 32, 16, 0, 1, 1, 1};
  CHECK(std::memcmp(m.fw.ubwc, ubwc, sizeof ubwc) == 0);
  CHECK(std::strcmp(x.b->rep.versionText, "video-firmware.vpu35.model     x") == 0);   // 5 NULs, trailing ones cut
  CHECK(x.b->rep.fsr == 0 && x.b->dbgLines >= 1 && std::strstr(x.b->fwLines[0], "VIDEO: system init"));
  for (unsigned i = 0; i < 10; ++i) CHECK(x.b->suspendResident() == kOk && x.b->resumeResident() == kOk);
  CHECK(m.fw.boots == 11 && m.fw.ifpcs == 11 && m.fw.pcPreps == 10 && m.fw.inits == 1);
  CHECK(m.count("scm remote0") == 10 && m.count("scm remote1") == 10 && m.count("scm init") == 1);
  for (size_t i = 0; i < m.fw.headerIds.size(); ++i) CHECK(m.fw.headerIds[i] == i);
  for (size_t i = 0; i < m.fw.packetIds.size(); ++i) CHECK(m.fw.packetIds[i] == i);
  // Stopped: PAS shut down, everything off, the SMMU exactly as found.
  CHECK(x.b->teardown() == kOk && x.b->teardownRc == kOk && m.count("scm shutdown") == 1);
  quiet(m, "the handshake and ten collapses");
  CHECK(m.allOff() && !m.fw.authed);
  released(m, x.b->plan);
  CHECK(m.count("smr valid 6464") == 1 && m.count("smr valid 6471") == 1);
  CHECK(m.first("gdsc mvs0 on") < m.first("smmu bank-on"));
  CHECK(m.last("scm shutdown") < m.first("smmu route-off"));
  CHECK(m.last("smmu global-sync") < m.last("mm1 off"));
}

// Another driver takes a bank while the core powers on: the bank is chosen after that, so ours is another one and theirs is untouched.
static void testBankClaimDuringPowerOn()
{
  Run x;
  constexpr uint32_t usbBank = 81, usbGroup = 2, usbCb = (128 + usbBank) * 4096, usbTtbr = 0x1234u << 12;
  x.m->R(kSmmu + usbCb + vsmmu::kSctlr) = 0;
  x.m->duringPowerOn = [](Model &m) {
    m.R(kSmmu + usbCb + vsmmu::kTtbr0Lo) = usbTtbr;
    m.R(kSmmu + usbCb + vsmmu::kSctlr) = 1;
    m.R(kSmmu + vsmmu::s2crOffset(usbGroup)) = usbBank;
    m.R(kSmmu + vsmmu::smrOffset(usbGroup)) = (1u << 31) | 0xa0u;
    m.groupsFound = m.snapshotSmmu();
  };
  CHECK(x.go() == kOk && x.b->firstHfi && x.b->plan.bank == 80);
  CHECK(x.b->teardown() == kOk);
  CHECK(x.m->R(kSmmu + usbCb + vsmmu::kTtbr0Lo) == usbTtbr);
  released(*x.m, x.b->plan);
  quiet(*x.m, "USB bank claim while the core powers on");
}

// A group or bank taken between the plan and its use is refused before the first register write.
static void testOwnerAfterPlan()
{
  for (unsigned kind = 0; kind < 4; ++kind) {
    Run x;
    const vsmmu::Plan p = vsmmu::plan([&](uint32_t off) { return x.m->rd(kSmmu + off); });
    CHECK(!p.error);
    if (kind == 0) x.m->R(kSmmu + vsmmu::smrOffset(p.group[0])) = 0x80000abc;
    if (kind == 1) x.m->R(kSmmu + p.cb() + vsmmu::kSctlr) = 1;
    if (kind >= 2) {
      x.m->R(kSmmu + vsmmu::smrOffset(50)) = kind == 2 ? 0x80000abc : 0x80001940;
      x.m->R(kSmmu + vsmmu::s2crOffset(50)) = p.bank;
    }
    const auto before = x.m->snapshotSmmu();
    vsmmu::Routed done;
    CHECK(vsmmu::apply(p, 0x880000000ull, x.b->ops, done) != nullptr);
    CHECK(!done.bank && !done.group[0] && !done.group[1] && x.m->writes == 0);
    CHECK(x.m->snapshotSmmu() == before);
  }
}

static void testSmmuPlatform()
{
  // An ignored FAULT write is acceptable only with both SMRs invalid, M clear, and completed TLB maintenance.
  {
    Run x;
    x.m->f.faultIgnored = true;
    CHECK(x.go() == kOk && x.b->teardown() == kOk);
    released(*x.m, x.b->plan);
    quiet(*x.m, "FAULT emulation");
  }
  // Real S1 mismatches still reject before PAS, but finish a legal partial release.
  for (unsigned i = 0; i < 2; ++i) {
    Run x;
    x.m->f.s1BadTcr = i == 0;
    x.m->f.s1BadSctlr = i == 1;
    CHECK(x.go() == kErrSmmu && x.b->rep.failedStep == kStepSmmuRoute);
    CHECK(x.m->count("scm init") == 0 && x.m->allOff());
    released(*x.m, x.b->plan);
    quiet(*x.m, "required S1 fields");
  }
  // Independently used ASID in TTBR0 OR TTBR1 refuses the transaction without touching that owner.
  for (unsigned off : {vsmmu::kTtbr0Hi, vsmmu::kTtbr1Hi}) {
    Run x;
    x.m->R(kSmmu + (128 + 2) * 4096 + off) = 80u << 16;
    CHECK(x.go() == kErrSmmu && !x.b->routed.bank && x.m->count("scm init") == 0);
    CHECK(x.m->R(kSmmu + (128 + 2) * 4096 + off) == 80u << 16);
    quiet(*x.m, "ASID collision");
  }
}

static void testStartFailures()
{
  struct Case {
    const char *name;
    void (*set)(Faults &);
    int error, step;
  } cases[] = {
      {"existing entry", [](Faults &f) { f.smmuExisting = true; }, kErrSmmu, kStepSmmuPlan},
      {"no bank", [](Faults &f) { f.smmuNoBank = true; }, kErrSmmu, kStepSmmuPlan},
      {"TLB sync stuck", [](Faults &f) { f.tlbStuck = true; }, kErrSmmu, kStepSmmuRoute},
      {"no boot", [](Faults &f) { f.fwNoBoot = true; }, kErrBoot, kStepCtrlStatus},
      {"UC region refused", [](Faults &f) { f.fwBadUc = true; }, kErrBoot, kStepCtrlStatus},
      {"no reply", [](Faults &f) { f.fwNoReply = true; }, kErrHfiTimeout, kStepHfiWait},
      {"INIT failed", [](Faults &f) { f.fwInitFail = true; }, kErrHfi, kStepHfiWait},
      {"system error", [](Faults &f) { f.fwSysError = true; }, kErrSysError, kStepHfiWait},
      {"no version", [](Faults &f) { f.fwNoVersion = true; }, kErrHfiTimeout, kStepHfiWait},
      {"auth", [](Faults &f) { f.scmFail = "auth"; }, kErrScm, kStepPasAuth},
  };
  for (const Case &c : cases) {
    Run x;
    c.set(x.m->f);
    if (x.m->f.smmuExisting) {
      x.m->R(kSmmu + vsmmu::smrOffset(5)) = 0x80001940;
      x.m->groupsFound = x.m->snapshotSmmu();
    }
    if (x.m->f.smmuNoBank) {
      for (unsigned b = 0; b < 83; ++b) x.m->R(kSmmu + (128 + b) * 4096) = 1;
      x.m->groupsFound = x.m->snapshotSmmu();
    }
    const int rc = x.go();
    if (rc != c.error || x.b->rep.failedStep != c.step)
      std::printf("  case %s: rc %d (%s) step %d\n", c.name, rc, errorName(rc), x.b->rep.failedStep);
    CHECK(rc == c.error && x.b->rep.failedStep == c.step && !x.b->firstHfi);
    Model &m = *x.m;
    CHECK(m.allOff() == !m.f.tlbStuck && !m.fw.authed && x.b->failure == (m.f.tlbStuck ? kErrSmmu : kOk));
    if (c.step == kStepSmmuPlan) CHECK(m.smmuWrites == 0 && m.snapshotSmmu() == m.groupsFound);   // refused before programming the SMMU
    else if (!m.f.tlbStuck) released(m, x.b->plan);
    CHECK(m.count("scm shutdown") == (c.step >= kStepPasAuth && c.step != kStepSmmuPlan && c.step != kStepSmmuRoute ? 1u : 0u));
    CHECK((m.count("scm init") == 0) == (c.step == kStepSmmuPlan || c.step == kStepSmmuRoute));
    // An answer that came is not lost with the one that did not.
    if (m.f.fwNoVersion) CHECK(m.logged("init 1 init-failed 0 version 0"));
    if (!m.f.tlbStuck) quiet(m, c.name);
  }
}

// ================================================================================================================= the sessions
static void testArenaMapping()
{
  Run x;
  CHECK(x.go() == kOk && x.b->tables.pageCount == vsmmu::kMaxSessionTablePages);
  Lease lease;
  lease.demand.mbpf = vload::mbpf(1920, 1088);
  CHECK(lease.layout.initCodec(caps::CodecId::Avc, 1920, 1088, 8));
  CHECK(x.b->admit(lease) == kOk && x.b->prepareResidentSession(lease) == kOk);
  CHECK(lease.layout.iovaBase == session::kArenaBase && lease.layout.cpu == lease.arena.cpu);
  for (unsigned i = 0; i < lease.arena.bytes / 4096; ++i)
    for (uint16_t stream : {kStreamFirst, kStreamSecond}) {
      uint64_t pa = 0;
      const bool mapped = x.m->translate(stream, session::kArenaBase + 4096 * i, &pa);
      CHECK(mapped == lease.layout.mapped(i) && (!mapped || pa == lease.arena.pages[i]));
    }
}

static void testDemandLifetime()
{
  for (unsigned kind = 0; kind < 4; ++kind) {
    Run x;
    CHECK(x.go() == kOk && x.b->firstHfi && x.b->pst.on && x.m->fw.authed);
    CHECK(x.m->fw.session == 0 && x.m->count("scm remote0") == 0);   // no autonomous session
    if (kind == 1) x.m->f.scmFail = "shutdown";
    if (kind == 2) x.m->f.tlbStuck = true;
    if (kind == 3) x.m->f.releaseSmrStuck = true;
    const int rc = x.b->teardown();
    CHECK(rc == (kind == 1 ? kErrScm : kind ? kErrSmmu : kOk));
    CHECK(x.b->failure == rc && x.m->allOff() == !kind && x.m->fw.authed == (kind == 1) && x.b->routed.bank == (kind != 0));
    quiet(*x.m, "teardown");
  }
  // A TLB sync timeout keeps the arena and fails the core.
  {
    Run x;
    CHECK(x.go() == kOk && x.b->firstHfi);
    const unsigned globalSyncsAfterBoot = x.m->count("smmu global-sync");
    Lease lease;
    CHECK(x.b->releaseResidentSession(lease) == kOk && lease.arena.cpu == nullptr);
    CHECK(lease.layout.initCodec(caps::CodecId::Vp9, 1920, 1088, 8));
    lease.demand.mbpf = vload::mbpf(1920, 1088);
    CHECK(x.b->prepareResidentSession(lease) == kErrHfi);   // only an admitted session maps an arena
    CHECK(x.b->admit(lease) == kOk && x.b->prepareResidentSession(lease) == kOk && lease.arena.cpu != nullptr);
    CHECK(x.m->count("smmu global-sync") == globalSyncsAfterBoot);
    x.m->f.tlbStuck = true;
    CHECK(x.b->releaseResidentSession(lease) == kErrSmmu && lease.arena.cpu != nullptr && x.b->failure == kErrSmmu);
    x.m->f.tlbStuck = false;
    CHECK(x.b->releaseResidentSession(lease) == kOk && lease.arena.cpu == nullptr && !x.b->leaseCount());
    CHECK(x.m->count("smmu global-sync") == globalSyncsAfterBoot);
  }
}

// Whatever made the core fail, teardown() turns it off, and the next run() starts it from cold with a session of before still holding its arena.
static void testRestart()
{
  for (unsigned kind = 0; kind < 6; ++kind) {
    Run x;
    CHECK(x.go() == kOk);
    Lease before, after;
    for (Lease *l : {&before, &after}) {
      l->demand.mbpf = vload::mbpf(1920, 1088);
      CHECK(l->layout.initCodec(caps::CodecId::Vp9, 1920, 1088, 8));
    }
    CHECK(x.b->admit(before) == kOk && x.b->prepareResidentSession(before) == kOk);
    if (kind == 0) x.b->failure = kErrHfiTimeout;
    if (kind == 1) x.b->watchdogSeen = 8;
    if (kind == 2) x.b->rep.fsr = 2;
    if (kind == 3) x.m->R(kIris + kWrapperIntrStatus) = 8;
    if (kind == 4) x.m->f.scmFail = "shutdown";
    if (kind == 5) { CHECK(x.b->suspendResident() == kOk); x.b->failure = kErrSmmu; }
    const int down = x.b->teardown();
    CHECK(down == (kind == 4 ? kErrScm : kOk) && x.b->failure == down);
    if (kind == 4) {   // it may still write to its memory: nothing opens until it is off
      CHECK(x.m->fw.authed && x.b->prepareResidentSession(before) != kOk);
      x.m->f.scmFail.clear();
      CHECK(x.b->teardown() == kOk && !x.b->failure);
    }
    CHECK(x.m->allOff() && !x.m->fw.authed && !x.b->firstHfi && !x.b->watchdogSeen && !x.b->residentCollapsed);
    CHECK(x.go() == kOk && x.b->firstHfi && x.m->fw.authed);
    CHECK(x.b->admit(after) == kOk && x.b->prepareResidentSession(after) == kOk);
    uint64_t pa = 0;
    CHECK(!x.m->translate(kStreamFirst, before.layout.iovaBase, &pa) && x.m->translate(kStreamFirst, after.layout.iovaBase, &pa));
    CHECK(x.b->releaseResidentSession(before) == kOk && x.m->translate(kStreamFirst, after.layout.iovaBase, &pa));
    CHECK(x.b->releaseResidentSession(after) == kOk && !x.b->leaseCount());
    quiet(*x.m, "restart after a failure");
  }
}

static void testZeroCopyLifecycle()
{
  // 1. Bind by retained md pointer: same md hits original slot with 0 SMMU writes;
  //    after unbind, a new md at the exact same address with new pages must NOT false-hit.
  {
    Run x;
    CHECK(x.go() == kOk && x.b->firstHfi);
    Lease lease;
    lease.demand.mbpf = 1;
    CHECK(x.b->admit(lease) == kOk);
    constexpr uint32_t kFrameBytes = 16 * 4096;
    CHECK(x.b->configureExternalBuffers(lease, kFrameBytes, zerocopy::kMaxSlots));
    std::vector<uint64_t> pages1(16), pages2(16);
    for (unsigned i = 0; i < 16; ++i) {
      pages1[i] = 0x9c0000000ull + uint64_t(i) * 4096;
      pages2[i] = 0x9d0000000ull + uint64_t(i) * 4096;
    }
    int mdSlot = 111;
    uint32_t iova1 = 0, iovaHit = 0, iova2 = 0;
    int slot1 = -1, slotHit = -1, slot2 = -1;
    struct Pin { bool released = false; unsigned bankSyncsAtRelease = 0; } pin1{false, 0}, pin2{false, 0};
    auto releaseCb = [&](void *h) {
      auto *p = static_cast<Pin *>(h);
      p->released = true;
      p->bankSyncsAtRelease = x.m->count("smmu bank-sync");
    };
    CHECK(x.b->importExternalBuffer(lease, &mdSlot, 0, kFrameBytes, pages1.data(), 16, &pin1, &iova1, &slot1, releaseCb) == kOk);
    CHECK(slot1 == 0 && iova1 == vsmmu::kZeroCopyBase);
    uint64_t pa = 0;
    // Single WB-RWA/SH_IS pageDesc path translates both L1[1] and L1[2] UC.
    CHECK(x.m->translate(kStreamFirst, iova1, &pa) && pa == pages1[0]);
    CHECK(x.m->translate(kStreamFirst, iova1 + 15 * 4096, &pa) && pa == pages1[15]);
    CHECK(x.m->translate(kStreamFirst, kIovaBase, &pa));

    // Same md while still inFlight must return 1 (slot-busy); once idle it hits slot 0 with 0 SMMU writes.
    CHECK(x.b->tryExternalBufferHit(lease, &mdSlot, 0, kFrameBytes, &iovaHit, &slotHit) == 1);
    CHECK(x.b->releaseExternalBufferInFlight(lease, slot1));
    const unsigned writesBeforeHit = x.m->writes;
    const unsigned gsyncBeforeHit = x.m->count("smmu global-sync");
    CHECK(x.b->tryExternalBufferHit(lease, &mdSlot, 0, kFrameBytes, &iovaHit, &slotHit) == kOk);
    CHECK(slotHit == slot1 && iovaHit == iova1 && lease.extSlots.hits == 1);
    CHECK(x.m->writes == writesBeforeHit && x.m->count("smmu global-sync") == gsyncBeforeHit);

    // Invalid/unmanaged page fails pre-validation without modifying tables or quarantining core.
    auto badPages = pages1;
    badPages[7] = 0x80000000ull; // outside XNU DRAM
    int badMd = 112;
    Pin badPin{};
    uint32_t badIova = 0; int badSlot = -1;
    CHECK(x.b->importExternalBuffer(lease, &badMd, 0, kFrameBytes, badPages.data(), 16, &badPin, &badIova, &badSlot, releaseCb) == kErrArgument);
    CHECK(!x.b->failure && !badPin.released && lease.extSlots.activeCount() == 1);

    // Unbind invariant: cannot unbind while firmware still holds slot (inFlight == true).
    CHECK(x.b->unbindAllExternalBuffers(lease, releaseCb, false) == kErrArgument);
    CHECK(!pin1.released && x.m->translate(kStreamFirst, iova1, &pa));

    // After FBD clears inFlight: unmap -> barrier -> per-bank tlbSync -> releaseCb (NO globalSync).
    CHECK(x.b->releaseExternalBufferInFlight(lease, slot1));
    const unsigned bankSyncBefore = x.m->count("smmu bank-sync");
    const unsigned gsyncBeforeUnbind = x.m->count("smmu global-sync");
    bool walkWasZeroInCb = false;
    auto checkOrderCb = [&](void *h) {
      walkWasZeroInCb = (vsmmu::walk(x.b->tables, iova1) == 0) && !x.m->translate(kStreamFirst, iova1, &pa);
      releaseCb(h);
    };
    CHECK(x.b->unbindAllExternalBuffers(lease, checkOrderCb, false) == kOk);
    CHECK(pin1.released && walkWasZeroInCb);
    CHECK(pin1.bankSyncsAtRelease == bankSyncBefore + 1);
    CHECK(x.m->count("smmu global-sync") == gsyncBeforeUnbind);

    // Reuse the EXACT same md pointer address with new physical pages -> must miss, remap pages2, not false-hit pages1.
    CHECK(x.b->tryExternalBufferHit(lease, &mdSlot, 0, kFrameBytes, &iova2, &slot2) == kErrNoMemory);
    CHECK(x.b->importExternalBuffer(lease, &mdSlot, 0, kFrameBytes, pages2.data(), 16, &pin2, &iova2, &slot2, releaseCb) == kOk);
    CHECK(x.m->translate(kStreamFirst, iova2, &pa) && pa == pages2[0]);
    CHECK(x.m->translate(kStreamFirst, iova2 + 15 * 4096, &pa) && pa == pages2[15]);

    // TLB sync failure during unbind marks whole core kErrSmmu and keeps handle pinned.
    CHECK(x.b->releaseExternalBufferInFlight(lease, slot2));
    x.m->f.tlbStuck = true;
    CHECK(x.b->unbindAllExternalBuffers(lease, releaseCb, false) == kErrSmmu);
    CHECK(x.b->failure == kErrSmmu && !pin2.released);
    x.m->f.tlbStuck = false;
    x.b->failure = kOk;

    // After STOP/CLOSE (firmwareQuiesced=true), unbindAllExternalBuffers releases all remaining handles.
    CHECK(x.b->unbindAllExternalBuffers(lease, releaseCb, true) == kOk);
    CHECK(pin2.released && lease.extSlots.activeCount() == 0);
    CHECK(lease.extSlots.restored == 2 && lease.extSlots.tlbFailures == 1 && lease.extSlots.leaked == 1);
  }

  // 2. Bounded slot pool: slots-full returns kErrNoMemory (per-frame copy fallback, no session lock-out) and LRU eviction preserves unbind order.
  {
    Run x;
    CHECK(x.go() == kOk && x.b->firstHfi);
    Lease lease;
    lease.demand.mbpf = 1;
    CHECK(x.b->admit(lease) == kOk);
    constexpr uint32_t kFrameBytes = 64 * 1024;
    CHECK(x.b->configureExternalBuffers(lease, kFrameBytes, 4));
    CHECK(lease.extSlots.window.count == 4);
    std::vector<uint64_t> pages(16);
    for (unsigned i = 0; i < 16; ++i) pages[i] = 0x9e0000000ull + uint64_t(i) * 4096;
    int mds[5] = {1, 2, 3, 4, 5};
    struct Pin { bool released = false; } pins[5];
    auto rel = [&](void *h) { static_cast<Pin *>(h)->released = true; };
    for (unsigned i = 0; i < 4; ++i) {
      uint32_t io = 0; int sl = -1;
      CHECK(x.b->importExternalBuffer(lease, &mds[i], 0, kFrameBytes, pages.data(), 16, &pins[i], &io, &sl, rel) == kOk && sl == int(i));
    }
    uint32_t fullIo = 0; int fullSl = -1;
    CHECK(x.b->importExternalBuffer(lease, &mds[4], 0, kFrameBytes, pages.data(), 16, &pins[4], &fullIo, &fullSl, rel) == kErrNoMemory);

    // Release slot 0 -> LRU eviction reuses slot 0 after unmap -> bank tlbSync -> release.
    CHECK(x.b->releaseExternalBufferInFlight(lease, 0));
    const unsigned syncPreEvict = x.m->count("smmu bank-sync");
    const unsigned gsyncPreEvict = x.m->count("smmu global-sync");
    CHECK(x.b->importExternalBuffer(lease, &mds[4], 0, kFrameBytes, pages.data(), 16, &pins[4], &fullIo, &fullSl, rel) == kOk);
    CHECK(fullSl == 0 && pins[0].released && lease.extSlots.evictions == 1);
    CHECK(x.m->count("smmu bank-sync") >= syncPreEvict + 2);
    CHECK(x.m->count("smmu global-sync") == gsyncPreEvict);
    CHECK(x.b->unbindAllExternalBuffers(lease, rel, true) == kOk);
    for (unsigned i = 0; i < 5; ++i) CHECK(pins[i].released);
  }
}

static void testSepFault()
{
  // With SEP 0 in TCR2 (what a bank left as found could hold), the model's hypervisor family faults every IOVA with bit 31 set: the
  // firmware would never see the queue table. Ours has SEP 7 (testHandshake runs through it); here a bank with SEP 0 faults, FSR says so.
  CHECK(vsmmu::tcr2For(2) == (2u | 7u << 15));
  CHECK(vsmmu::kTcrVideo == 0x00803520u && vsmmu::kMair0Video == 0xf404ff44u);
  CHECK((vsmmu::pageDesc(0x80000000ull) & (3ull << 8 | 7ull << 2)) == (vsmmu::kShInner | vsmmu::kAttrCache));
  Model m;
  uint64_t pa = 0;
  m.R(kSmmu + vsmmu::smrOffset(10)) = 0x80001940;
  m.R(kSmmu + vsmmu::s2crOffset(10)) = 80;
  const uint32_t cb = (128 + 80) * 4096;
  m.R(kSmmu + cb) = 1;
  m.R(kSmmu + cb + vsmmu::kTcr) = 32;
  m.R(kSmmu + cb + vsmmu::kTcr2) = 2;   // SEP 0
  CHECK(!m.translate(kStreamFirst, kIovaBase, &pa) && (m.R(kSmmu + cb + vsmmu::kFsr) & 2));
}

// ============================================================================================================ the pieces alone
static void testQueues()
{
  std::vector<uint32_t> buf(kUcBytes / 4, 0);
  hfi::Mem m;
  m.uc = buf.data();
  hfi::initQueues(m);
  CHECK(m.ld(hfi::kTblSize) == 456 && m.ld(hfi::kTblQhdr0Offset) == 288 && m.ld(hfi::kTblQhdrSize) == 56 && m.ld(hfi::kTblNumQ) == 3);
  CHECK(m.ld(hfi::kTblName) == ('i' | 'r' << 8 | 'i' << 16 | 's' << 24));
  CHECK(m.ld(hfi::qhdr(0) + hfi::kQStart) == kIovaBase + 456 && m.ld(hfi::qhdr(2) + hfi::kQStart) == kIovaBase + 456 + 2 * kHfiQueueBytes);
  CHECK(m.ld(hfi::qhdr(1) + hfi::kQRxReq) == 1 && m.ld(hfi::qhdr(2) + hfi::kQRxReq) == 0 && m.ld(kSfrOffset) == 4096);
  auto bar = [] {};
  // A packet across the end of the queue: written in two parts, read back whole.
  const uint32_t end = kHfiQueueBytes / 4;
  m.st(hfi::qhdr(1) + hfi::kQWrite, end - 3);
  m.st(hfi::qhdr(1) + hfi::kQRead, end - 3);
  uint32_t pkt[16];
  for (unsigned i = 0; i < 16; ++i) pkt[i] = 0x1000 + i;
  pkt[0] = 64;
  CHECK(hfi::write(m, 1, pkt, 64, bar) == 0 && m.ld(hfi::qhdr(1) + hfi::kQWrite) == 13);
  uint32_t out[1024], bytes = 0;
  CHECK(hfi::read(m, 1, out, sizeof out, &bytes, bar) == 0 && bytes == 64 && std::memcmp(out, pkt, 64) == 0);
  CHECK(m.ld(hfi::qhdr(1) + hfi::kQRead) == 13 && hfi::read(m, 1, out, sizeof out, &bytes, bar) == 1);
  // A full queue refuses; an oversized packet is dropped; a zero size is an error; indices outside the queue are refused.
  m.st(hfi::qhdr(0) + hfi::kQWrite, 0);
  m.st(hfi::qhdr(0) + hfi::kQRead, 16);
  CHECK(hfi::write(m, 0, pkt, 64, bar) == -1);
  m.st(hfi::qbase(2), 8192);
  m.st(hfi::qhdr(2) + hfi::kQWrite, 100);
  CHECK(hfi::read(m, 2, out, sizeof out, &bytes, bar) == -2 && m.ld(hfi::qhdr(2) + hfi::kQRead) == 100);
  m.st(hfi::qbase(2) + 400, 0);
  m.st(hfi::qhdr(2) + hfi::kQWrite, 120);
  CHECK(hfi::read(m, 2, out, sizeof out, &bytes, bar) == -1);
  m.st(hfi::qhdr(2) + hfi::kQWrite, end);
  CHECK(hfi::read(m, 2, out, sizeof out, &bytes, bar) == -3);
}

static void testPackets()
{
  uint32_t b[1024];
  hfi::Ids ids;
  CHECK(hfi::sysInit(b, ids) == 320 && b[7] == 8 && b[2] == 0 && ids.header == 1 && ids.packet == 8);
  CHECK(b[8] == 36 && b[9] == kHfiCmdInit && b[10] == 7 && b[11] == kHfiPayloadU32 && b[16] == kHfiArchLx);
  CHECK(b[17] == 36 && b[18] == kHfiPropUbwcMaxChannels && b[25] == 8 && b[18 + 9 * 6] == kHfiPropUbwcBankSpreading);
  CHECK(hfi::imageVersion(b, ids) == 64 && b[9] == kHfiPropImageVersion && b[10] == (2 | 1 | 8) && b[13] == 8 && b[2] == 1);
  CHECK(hfi::interframePowerCollapse(b, ids) == 68 && b[9] == kHfiPropIntraFramePc && b[16] == 1);
  CHECK(hfi::pcPrep(b, ids) == 64 && b[9] == kHfiCmdPowerCollapse && b[10] == 0 && ids.header == 4 && ids.packet == 11);
  // Answers.
  hfi::Reply r;
  uint32_t a[48] = {64, 0, 5, 0, 0, 0, 0, 1, 32, kHfiCmdInit, kHfiFwSuccess, 0, 0, 0, 0, 0};
  CHECK(hfi::parse(a, 64, r) && r.initDone && !r.initFailed);
  a[10] = 0;
  hfi::Reply f;
  CHECK(hfi::parse(a, 64, f) && f.initFailed);
  hfi::Reply e;
  a[9] = 0x05000001;
  a[10] = kHfiFwSystemError;
  CHECK(hfi::parse(a, 64, e) && e.sysError && e.errorType == 0x05000001);
  hfi::Reply e2;
  a[9] = kHfiCmdInit;
  a[10] = kHfiFwSuccess | kHfiFwSystemError;
  CHECK(hfi::parse(a, 64, e2) && e2.sysError);
  hfi::Reply bad;
  a[8] = 200;   // a packet past the message's end
  CHECK(!hfi::parse(a, 64, bad) && bad.malformed == 1);
  a[8] = 32;
  a[0] = 60;
  CHECK(!hfi::parse(a, 64, bad));
  a[0] = 64;
  a[1] = 3;     // a session's message: not ours to answer yet, counted
  hfi::Reply s;
  CHECK(hfi::parse(a, 64, s) && s.sessionHeaders == 1 && !s.initDone);
  // The version string: 128 bytes, NULs as spaces, short ones refused.
  uint32_t v[8 + 8 + 32] = {64 + 128, 0, 1, 0, 0, 0, 0, 1, 32 + 128, kHfiPropImageVersion, 1, 0, 0, 0, 0, 0};
  std::memcpy(v + 16, "abc\0def", 8);
  hfi::Reply vr;
  CHECK(hfi::parse(v, 192, vr) && vr.version && std::strncmp(vr.text, "abc def", 7) == 0 && std::strlen(vr.text) == 127);
  v[0] = 64 + 8;
  v[8] = 40;
  hfi::Reply vs;
  CHECK(hfi::parse(v, 72, vs) && !vs.version && vs.malformed == 1);
  // A debug line.
  uint32_t d[8] = {24, 1, 0, 0, 0, 0, 0, 0};
  std::memcpy(reinterpret_cast<uint8_t *>(d) + 17, "hi\n!", 4);
  char line[16];
  CHECK(hfi::debugText(d, 32, line, sizeof line) && std::strcmp(line, "hi!") == 0);
}

static void testSmmuPieces()
{
  Model m;
  auto rd = [&m](uint32_t off) { return m.R(kSmmu + off); };
  vsmmu::Plan p = vsmmu::plan(rd);
  CHECK(!p.error && p.group[0] == 99 && p.group[1] == 98 && p.bank == 80 && p.freeGroups == 97 && p.pasize == 2);
  CHECK(p.s2crFound[0] == 0x0300006e && p.cbarFound == 0);
  m.R(kSmmu + vsmmu::kScr0) = vsmmu::kScr0ExidEnable;
  CHECK(vsmmu::plan(rd).error);
  m.R(kSmmu + vsmmu::kScr0) = 0;
  m.R(kSmmu + vsmmu::kIdr2) = 1u << 12;   // 32-bit output
  CHECK(vsmmu::plan(rd).error);
  m.R(kSmmu + vsmmu::kIdr2) = 1u << 12 | 2u << 4;
  m.R(kSmmu + vsmmu::kIdr0) = 100;        // no stage 1
  CHECK(vsmmu::plan(rd).error);
  m.R(kSmmu + vsmmu::kIdr0) = 1u << 30 | 3;
  m.R(kSmmu + vsmmu::smrOffset(2)) = 0x80000001;
  CHECK(vsmmu::plan(rd).error && std::strstr(vsmmu::plan(rd).error, "fewer than two"));
  m.R(kSmmu + vsmmu::kIdr0) = 1u << 30 | 100;
  m.R(kSmmu + vsmmu::smrOffset(7)) = 0x800f1940;   // a masked group covering 0x1940..0x194f
  CHECK(vsmmu::plan(rd).error && std::strstr(vsmmu::plan(rd).error, "already has"));
  // The table: mapped pages, scratch for the rest, faults outside; a page outside XNU's RAM is refused.
  std::vector<uint64_t> mem(vsmmu::kTablePages * 512);
  vsmmu::Tables t;
  t.cpu = mem.data();
  t.pa = 0x8e1000000ull;
  std::vector<uint64_t> pages(vsmmu::kUcPages);
  for (unsigned i = 0; i < vsmmu::kUcPages; ++i) pages[i] = 0x900000000ull + 0x2000ull * i;
  CHECK(vsmmu::build(t, pages.data(), vsmmu::kUcPages, 0x8e0000000ull));
  CHECK(vsmmu::walk(t, kIovaBase + 0x123) == pages[0] + 0x123 && vsmmu::walk(t, kIovaBase + kUcBytes - 4) == pages.back() + 0xffc);
  CHECK(vsmmu::walk(t, kIovaBase + kUcBytes) == 0x8e0000000ull && vsmmu::walk(t, kIovaBase + kUcRegionBytes) == 0);
  CHECK(vsmmu::walk(t, kIovaBase - 4) == 0 && vsmmu::walk(t, 0x10000000) == 0);
  pages[3] = 0x80000000ull;
  CHECK(!vsmmu::build(t, pages.data(), vsmmu::kUcPages, 0x8e0000000ull));
  // Generic L1->L2->L3 map/unmap across L1[2] and L1[3] up to kIovaLimit - 4096, plus pool exhaustion.
  std::vector<uint64_t> fullMem(vsmmu::kMaxSessionTablePages * 512);
  vsmmu::Tables full{fullMem.data(), 0x8e1000000ull, vsmmu::kMaxSessionTablePages};
  pages[3] = 0x900006000ull;
  CHECK(vsmmu::build(full, pages.data(), vsmmu::kUcPages, 0x8e0000000ull) && full.usedPages == vsmmu::kTablePages);
  CHECK(vsmmu::map(full, 0xbffff000u, 0x910000000ull));
  CHECK(vsmmu::map(full, 0xc0000000u, 0x910001000ull));
  CHECK(vsmmu::map(full, uint32_t(kIovaLimit - 4096u), 0x910002000ull));
  CHECK(vsmmu::walk(full, 0xbffff010u) == 0x910000010ull && vsmmu::walk(full, 0xc0000020u) == 0x910001020ull);
  CHECK(vsmmu::walk(full, uint32_t(kIovaLimit - 4096u)) == 0x910002000ull);
  vsmmu::unmap(full, 0xbffff000u, 2);
  CHECK(!vsmmu::walk(full, 0xbffff000u) && !vsmmu::walk(full, 0xc0000000u));
  CHECK(vsmmu::walk(full, uint32_t(kIovaLimit - 4096u)) == 0x910002000ull);
  vsmmu::Tables tiny{fullMem.data(), 0x8e1000000ull, vsmmu::kTablePages};
  CHECK(vsmmu::build(tiny, pages.data(), vsmmu::kUcPages, 0x8e0000000ull));
  CHECK(!vsmmu::map(tiny, 0xc0000000u, 0x910001000ull));
}

static void testResidentSleepResume()
{
  // A sleep and a wake write no line on success: Linux logs the power sequence with
  // dev_dbg() and reports only what fails. The one line per event is setPowerState()'s, in Sm8750Video.cpp.
  {
    Run x;
    CHECK(x.go() == kOk && x.b->firstHfi);
    x.m->lines.clear();
    CHECK(x.b->suspendResident() == kOk && x.b->residentCollapsed);
    CHECK(x.b->resumeResident() == kOk && !x.b->residentCollapsed && x.b->pst.on);
    if (!x.m->lines.empty())
      std::printf("  a sleep and wake wrote %zu lines; first: %s\n", x.m->lines.size(), x.m->lines[0].c_str());
    CHECK(x.m->lines.empty());
    CHECK(x.b->teardown() == kOk);
  }
  {
    Run x;
    CHECK(x.go() == kOk && x.b->firstHfi && !x.b->residentCollapsed);
    Lease lease;
    lease.demand.mbpf = vload::mbpf(1920, 1088);
    CHECK(x.b->admit(lease) == kOk);
    const unsigned remote0 = x.m->count("scm remote0");
    const unsigned remote1 = x.m->count("scm remote1");
    CHECK(x.b->suspendResident() == kOk && x.b->residentCollapsed && !x.b->pst.on);
    CHECK(x.m->allOff() && x.m->fw.authed);
    CHECK(x.m->count("scm remote0") == remote0 + 1);
    CHECK(x.b->suspendResident() == kOk && x.m->count("scm remote0") == remote0 + 1);
    CHECK(lease.layout.initCodec(caps::CodecId::Avc, 1920, 1088, 8));
    CHECK(x.b->prepareResidentSession(lease) == kOk && !x.b->residentCollapsed && x.b->pst.on && lease.arena.cpu != nullptr);
    CHECK(x.m->count("scm remote1") == remote1 + 1);
    CHECK(x.b->releaseResidentSession(lease) == kOk && x.b->teardown() == kOk && x.m->allOff());
  }
  // A wake that brings the core up but not its clock has still brought it up.
  {
    Run x;
    CHECK(x.go() == kOk && x.b->firstHfi);
    Lease lease;
    lease.demand.mbpf = vload::mbpf(1920, 1088);   // a decoder not measured yet: 253 MHz, above the clock of a wake
    lease.demand.fps = vload::kMaximumFps;
    lease.demand.decoder = true;
    CHECK(x.b->admit(lease) == kOk && x.b->suspendResident() == kOk);
    x.m->f.pllNoLatchAck = true;
    CHECK(x.b->resumeResident() == kOk && !x.b->residentCollapsed && !x.b->failure && x.b->pst.pllDirty);
    x.m->f.pllNoLatchAck = false;
    CHECK(x.b->releaseResidentSession(lease) == kOk && x.b->teardown() == kOk);
  }
  {
    Run x;
    CHECK(x.go() == kOk && x.b->firstHfi);
    x.m->fw.wfi = false; x.m->fw.idle = false; x.m->fw.pcReady = false;
    CHECK(x.b->suspendResident() == kErrPc && !x.b->residentCollapsed && x.b->pst.on && !x.b->failure);
    x.m->fw.wfi = true; x.m->fw.idle = true;
    // The secure world's refusal is not "try again": the core is torn down.
    x.m->f.scmFail = "remote0";
    CHECK(x.b->suspendResident() == kErrScm && !x.b->residentCollapsed && x.b->failure == kErrScm);
    CHECK(x.b->teardown() == kOk && x.m->allOff());
  }
  // Sleep with active L1[1] zero-copy buffers: refuse while inFlight, unbind before power-off when idle, and leave no stale mappings on wake.
  {
    Run x;
    CHECK(x.go() == kOk && x.b->firstHfi && !x.b->residentCollapsed);
    Lease lease;
    lease.demand.mbpf = 1;
    CHECK(x.b->admit(lease) == kOk);
    constexpr unsigned kPages = 8;
    constexpr uint32_t kFrameBytes = kPages * 4096u;
    CHECK(x.b->configureExternalBuffers(lease, kFrameBytes, zerocopy::kMaxSlots));
    std::vector<uint64_t> pages1(kPages), pages2(kPages), pagesNew(kPages);
    for (unsigned i = 0; i < kPages; ++i) {
      pages1[i] = 0x9c0000000ull + uint64_t(i) * 4096ull;
      pages2[i] = 0x9d0000000ull + uint64_t(i) * 4096ull;
      pagesNew[i] = 0x9e0000000ull + uint64_t(i) * 4096ull;
    }
    int md1 = 10, md2 = 20;
    uint32_t iova1 = 0, iova2 = 0, iovaNew = 0;
    int slot1 = -1, slot2 = -1, slotNew = -1;
    struct Pin { bool released = false, powerWasOn = false, walkZero = false; unsigned remote0AtRelease = 0; };
    Pin pin1{}, pin2{};
    const unsigned remote0Pre = x.m->count("scm remote0");
    auto relCb = [&](void *h) {
      auto *p = static_cast<Pin *>(h);
      p->released = true;
      p->powerWasOn = x.b->pst.on;
      p->remote0AtRelease = x.m->count("scm remote0");
      p->walkZero = (vsmmu::walk(x.b->tables, vsmmu::kZeroCopyBase) == 0) &&
                    (vsmmu::walk(x.b->tables, vsmmu::kZeroCopyBase + kFrameBytes) == 0);
    };
    CHECK(x.b->importExternalBuffer(lease, &md1, 0, kFrameBytes, pages1.data(), kPages, &pin1, &iova1, &slot1, relCb) == kOk);
    CHECK(x.b->importExternalBuffer(lease, &md2, 0, kFrameBytes, pages2.data(), kPages, &pin2, &iova2, &slot2, relCb) == kOk);
    uint64_t pa = 0;
    CHECK(x.m->translate(kStreamFirst, iova1, &pa) && pa == pages1[0]);
    CHECK(x.m->translate(kStreamFirst, iova2 + (kPages - 1) * 4096u, &pa) && pa == pages2[kPages - 1]);

    // While firmware holds an external slot in flight, sleep collapse is refused without unmapping.
    CHECK(x.b->suspendResident(relCb) == kErrPc);
    CHECK(!x.b->residentCollapsed && x.b->pst.on && !x.b->failure);
    CHECK(!pin1.released && !pin2.released && x.m->translate(kStreamFirst, iova1, &pa));

    // Once idle, suspendResident unbinds & TLB-syncs L1[1] strictly BEFORE VPU power collapse.
    CHECK(x.b->releaseExternalBufferInFlight(lease, slot1));
    CHECK(x.b->releaseExternalBufferInFlight(lease, slot2));
    const unsigned gsyncPreSleep = x.m->count("smmu global-sync");
    CHECK(x.b->suspendResident(relCb) == kOk && x.b->residentCollapsed && !x.b->pst.on && x.m->allOff());
    CHECK(lease.extSlots.activeCount() == 0 && lease.extSlots.restored == 2);
    CHECK(pin1.released && pin1.powerWasOn && pin1.walkZero && pin1.remote0AtRelease == remote0Pre);
    CHECK(pin2.released && pin2.powerWasOn && pin2.walkZero && pin2.remote0AtRelease == remote0Pre);
    CHECK(x.m->count("smmu global-sync") == gsyncPreSleep);

    // After wake (resumeResident), no stale SMMU L1[1] mappings exist and old md misses until re-imported.
    const unsigned bankSyncPreWake = x.m->count("smmu bank-sync");
    CHECK(x.b->resumeResident() == kOk && !x.b->residentCollapsed && x.b->pst.on);
    CHECK(x.m->count("smmu bank-sync") > bankSyncPreWake);
    for (unsigned p = 0; p < kPages; ++p) {
      CHECK(vsmmu::walk(x.b->tables, iova1 + 4096u * p) == 0);
      CHECK(vsmmu::walk(x.b->tables, iova2 + 4096u * p) == 0);
    }
    uint32_t hitIo = 0; int hitSl = -1;
    CHECK(x.b->tryExternalBufferHit(lease, &md1, 0, kFrameBytes, &hitIo, &hitSl) == kErrNoMemory);

    // Re-configure L1[1] after wake and bind md1 with fresh pagesNew -> translates new pages only.
    CHECK(x.b->configureExternalBuffers(lease, kFrameBytes, zerocopy::kMaxSlots));
    Pin pinNew{};
    CHECK(x.b->importExternalBuffer(lease, &md1, 0, kFrameBytes, pagesNew.data(), kPages, &pinNew, &iovaNew, &slotNew, relCb) == kOk);
    CHECK(x.m->translate(kStreamFirst, iovaNew, &pa) && pa == pagesNew[0]);
    CHECK(x.b->releaseExternalBufferInFlight(lease, slotNew));
    CHECK(x.b->unbindAllExternalBuffers(lease, relCb, true) == kOk && pinNew.released);
    CHECK(x.b->teardown() == kOk && x.m->allOff());
  }
  // TLB sync failure during pre-sleep unbind quarantines without powering off and keeps descriptor pinned.
  {
    Run x;
    CHECK(x.go() == kOk && x.b->firstHfi);
    Lease lease;
    lease.demand.mbpf = 1;
    CHECK(x.b->admit(lease) == kOk);
    constexpr uint32_t kFrameBytes = 8 * 4096u;
    CHECK(x.b->configureExternalBuffers(lease, kFrameBytes, zerocopy::kMaxSlots));
    std::vector<uint64_t> pages(8);
    for (unsigned i = 0; i < 8; ++i) pages[i] = 0x9f0000000ull + uint64_t(i) * 4096ull;
    int md = 33; uint32_t io = 0; int sl = -1;
    struct Pin { bool released = false; } pin{};
    auto relCb = [&](void *h) { static_cast<Pin *>(h)->released = true; };
    CHECK(x.b->importExternalBuffer(lease, &md, 0, kFrameBytes, pages.data(), 8, &pin, &io, &sl, relCb) == kOk);
    CHECK(x.b->releaseExternalBufferInFlight(lease, sl));
    x.m->f.tlbStuck = true;
    CHECK(x.b->suspendResident(relCb) == kErrSmmu);
    CHECK(x.b->failure == kErrSmmu && !x.b->residentCollapsed && x.b->pst.on);
    CHECK(!pin.released && lease.extSlots.tlbFailures == 1 && lease.extSlots.leaked == 1);
    x.m->f.tlbStuck = false;
    x.b->failure = kOk;
    CHECK(x.b->unbindAllExternalBuffers(lease, relCb, true) == kOk && pin.released);
    CHECK(x.b->teardown() == kOk && x.m->allOff());
  }
}

// The owner's own file when it is on this Mac: the real pin, the real headers.
static void testRealFirmware()
{
  const char *path = std::getenv("VIDEO_HOST_FW");
  if (!path || !*path) {
    std::printf("Sm8750Video bring-up host tests: the owner's vpu35_4v.mbn not given (VIDEO_HOST_FW): its check skipped\n");
    return;
  }
  FILE *f = std::fopen(path, "rb");
  if (!f) {
    std::printf("Sm8750Video bring-up host tests: %s not readable: its check skipped\n", path);
    return;
  }
  std::vector<uint8_t> bytes;
  uint8_t chunk[65536];
  for (size_t n; (n = std::fread(chunk, 1, sizeof chunk, f)) > 0;) bytes.insert(bytes.end(), chunk, chunk + n);
  std::fclose(f);
  Model m;
  m.image = bytes;
  Ops<Model> ops(m);
  FwState st;
  Firmware<Ops<Model>> fw(ops, st);   // the real pin
  CHECK(fw.check(bytes.data(), bytes.size()) == kOk && st.pinOk == 1);
  CHECK(st.mdt.relocatable && st.span <= kCarveoutBytes && st.loadable > 0 && st.metaBytes > 0 && st.metaBytes < 64 * 1024);
  uint64_t stored = 0;
  for (unsigned i = 0; i < st.mdt.count; ++i)
    if (st.mdt.segment[i].load) stored += st.mdt.segment[i].file_size;
  std::printf("Sm8750Video bring-up host tests: the owner's vpu35_4v.mbn: pin ok; %s; %llu bytes to store\n",
              m.lines.empty() ? "" : m.lines.back().c_str() + 10, (unsigned long long)stored);
}

// The firmware's debug lines are kept and written with a failure: oldest first, before and after the ring wraps.
static void testFwLines()
{
  Run x;
  for (unsigned stored : {1u, 3u, 40u}) {
    Model log;
    x.b->fwLineCount = 0;
    memset(x.b->fwLines, 0, sizeof x.b->fwLines);
    for (unsigned i = 0; i < stored; ++i) std::snprintf(x.b->fwLines[i % Bringup<Model>::kFwLines], Bringup<Model>::kFwLineBytes, "fw line %u", i);
    x.b->fwLineCount = stored;
    x.b->printFwLines(log);
    const unsigned want = stored < Bringup<Model>::kFwLines ? stored : Bringup<Model>::kFwLines;
    bool ordered = log.lines.size() == want;
    for (unsigned i = 0; ordered && i < want; ++i) {
      char expected[32];
      std::snprintf(expected, sizeof expected, "fw: fw line %u", stored - want + i);
      ordered = log.lines[i] == expected;
    }
    if (!ordered) std::printf("  %u firmware lines kept: %zu written, first \"%s\"\n", stored, log.lines.size(),
                              log.lines.empty() ? "" : log.lines[0].c_str());
    CHECK(ordered);
  }
}

// A decoder session's preparation writes no line.
static void testQuietSessionPrepare()
{
  Run x;
  CHECK(x.go() == kOk && x.b->firstHfi);
  Lease lease;
  lease.demand.mbpf = vload::mbpf(1920, 1088);
  CHECK(x.b->admit(lease) == kOk);
  CHECK(lease.layout.initCodec(caps::CodecId::Avc, 1920, 1088, 8));
  x.m->lines.clear();
  CHECK(x.b->prepareResidentSession(lease) == kOk && lease.arena.cpu != nullptr);
  CHECK(x.b->configureExternalBuffers(lease, 1920 * 1088, 4));
  if (!x.m->lines.empty()) std::printf("  a session's preparation wrote %zu lines; first: %s\n", x.m->lines.size(), x.m->lines[0].c_str());
  CHECK(x.m->lines.empty());
  CHECK(x.b->releaseResidentSession(lease) == kOk && x.b->teardown() == kOk);
}

static void testOppScaling()
{
  // Every DT OPP's rate from its PLL0 words; both rails never fall as the rate rises.
  for (unsigned i = 0; i < kVideoOppCount; ++i) {
    CHECK(vload::oppHz(kVideoOpps[i]) / 1000000 == kVideoOpps[i].coreMHz);
    CHECK(i == 0 || (kVideoOpps[i].mxcVlvl >= kVideoOpps[i - 1].mxcVlvl && kVideoOpps[i].mmcxVlvl >= kVideoOpps[i - 1].mmcxVlvl));
  }

  Run x;
  auto &m = *x.m;
  auto &b = *x.b;
  Lease idle;
  CHECK(b.setOpp(1) == kErrArgument); // refused when unpowered
  CHECK(x.go() == kOk);
  CHECK(b.pst.oppIndex == 0 && b.pst.railOppIndex == 0 && !b.pst.pllDirty &&
        m.pllActiveL == kPllConfigL && m.mxc == kMxcSvs && m.mmcx == kMmcxNomL1);

  // 0 -> 1 (240 -> 338 MHz): zero extra RPMh commands, CAL_L preserved, L=0x34 alpha=0xd000 latched.
  const uint32_t reqBefore = b.votes.requests;
  CHECK(b.setOpp(1) == kOk);
  CHECK(b.pst.oppIndex == 1 && b.pst.railOppIndex == 1 && b.votes.requests == reqBefore);
  CHECK(m.pllActiveL == 0x34 && m.pllActiveAlpha == 0xd000);
  CHECK((m.R(kVideoCc + kCcPll0 + kPllL) & ~kPllLValMask) == kPllCalL);

  // 1 -> 5 (338 -> 570 MHz): MXC rises to NOM (hlvl 6) BEFORE PLL latches 0x59/0x1000; MMCX stays at display floor.
  m.events.clear();
  CHECK(b.setOpp(5) == kOk);
  CHECK(b.pst.oppIndex == 5 && b.pst.railOppIndex == 5 && m.mxc == 6 && m.mmcx == kMmcxNomL1);
  CHECK(m.pllActiveL == 0x59 && m.pllActiveAlpha == 0x1000);
  CHECK(m.first("vote mxc 6") >= 0 && m.first("pll latch 89") > m.first("vote mxc 6"));

  // 5 -> 0 (570 -> 240 MHz): PLL lowers to 0x25/0x8000 BEFORE MXC lowers back to SVS (hlvl 4).
  m.events.clear();
  CHECK(b.setOpp(0) == kOk);
  CHECK(b.pst.oppIndex == 0 && b.pst.railOppIndex == 0 && m.mxc == kMxcSvs && m.mmcx == kMmcxNomL1);
  CHECK(m.pllActiveL == kPllConfigL && m.pllActiveAlpha == kPllConfigAlpha);
  CHECK(m.first("pll latch 37") >= 0 && m.first("vote mxc 4") > m.first("pll latch 37"));

  // Fault 1: latch ACK timeout on raise -> direct releaseResidentSession() cleans PLL L_VAL & lowers MXC (no rail leak).
  m.f.pllNoLatchAck = true;
  CHECK(b.setOpp(5) == kErrPll);
  CHECK(b.pst.oppIndex == 0 && b.pst.railOppIndex == 5 && b.pst.pllDirty && !(m.R(kVideoCc + kCcPll0) & kPllLatchInput));
  CHECK(m.mxc == 6);
  m.f.pllNoLatchAck = false;
  CHECK(b.releaseResidentSession(idle) == kOk);
  CHECK(b.pst.oppIndex == 0 && b.pst.railOppIndex == 0 && !b.pst.pllDirty &&
        m.pllActiveL == kPllConfigL && m.mxc == kMxcSvs);

  // Fault 2: latch ACK timeout followed by failed controllerOff() restore during suspend -> resumeResident()
  // reprograms standby PLL0 back to 720 MHz before pllEnable() (no under-voltage violation or permanent kErrPll brick).
  {
    Run x2;
    auto &m2 = *x2.m;
    auto &b2 = *x2.b;
    CHECK(x2.go() == kOk);
    m2.f.pllNoLatchAck = true;
    CHECK(b2.setOpp(5) == kErrPll);
    CHECK(b2.suspendResident() == kOk && b2.residentCollapsed);
    CHECK(b2.pst.pllDirty && b2.pst.offWarnings == 1 && m2.mxc == 0 && m2.mmcx == kMmcxNomL1);
    CHECK(b2.setOpp(5) == kErrArgument); // refused while collapsed
    m2.f.pllNoLatchAck = false;
    CHECK(b2.resumeResident() == kOk && !b2.residentCollapsed);
    CHECK(b2.pst.oppIndex == 0 && b2.pst.railOppIndex == 0 && !b2.pst.pllDirty &&
          m2.pllActiveL == kPllConfigL && m2.pllActiveAlpha == kPllConfigAlpha && m2.mxc == kMxcSvs);
    CHECK(m2.violations.empty());
  }

  // Fault 3: LOCK_DET timeout post-latch leaves pllDirty=true and railOppIndex=2; subsequent setOpp(0) recovers cleanly.
  m.f.pllNoLock = true;
  CHECK(b.setOpp(5) == kErrPll);
  CHECK(b.pst.pllDirty && b.pst.railOppIndex == 5 && m.mxc == 6);
  m.f.pllNoLock = false;
  CHECK(b.setOpp(0) == kOk);
  CHECK(b.pst.oppIndex == 0 && b.pst.railOppIndex == 0 && !b.pst.pllDirty &&
        m.pllActiveL == kPllConfigL && m.mxc == kMxcSvs);

  // Fault 4: scale-down railsLevel() failure keeps railOppIndex raised so retry lowers MXC back to SVS (no MXC leak).
  CHECK(b.setOpp(5) == kOk && b.pst.oppIndex == 5 && b.pst.railOppIndex == 5 && m.mxc == 6);
  m.f.rpmhFails = true;
  CHECK(b.setOpp(0) == kErrRpmh);
  CHECK(b.pst.oppIndex == 0 && b.pst.railOppIndex == 5 && !b.pst.pllDirty && m.pllActiveL == kPllConfigL && m.mxc == 6);
  m.f.rpmhFails = false;
  CHECK(b.setOpp(0) == kOk);
  CHECK(b.pst.oppIndex == 0 && b.pst.railOppIndex == 0 && m.mxc == kMxcSvs);

  // Fault 5: railsDown() failure during off() while railOppIndex == 5 leaves railsUp == true and MXC at NOM;
  // subsequent power.on() must NOT clobber railOppIndex to 0 so setOpp(0) still lowers MXC back to SVS.
  {
    Run x3;
    auto &m3 = *x3.m;
    auto &b3 = *x3.b;
    CHECK(x3.go() == kOk);
    CHECK(b3.setOpp(5) == kOk && b3.pst.railOppIndex == 5 && m3.mxc == 6);
    m3.f.rpmhFails = true;
    CHECK(b3.power.off() == kErrRpmh);
    CHECK(b3.pst.railsUp && b3.pst.railOppIndex == 5 && !b3.pst.pll && m3.mxc == 6);
    m3.f.rpmhFails = false;
    CHECK(b3.power.on() == kOk);
    CHECK(b3.pst.oppIndex == 0 && b3.pst.railOppIndex == 5 && m3.mxc == 6);
    CHECK(b3.setOpp(0) == kOk && b3.pst.railOppIndex == 0 && m3.mxc == kMxcSvs);
    CHECK(m3.violations.empty());
  }

  // Clean sleep/wake while at OPP 2 -> standby restores 720 MHz, resume boots at 240 MHz, re-applying OPP 2 works.
  CHECK(b.setOpp(5) == kOk && b.pst.oppIndex == 5);
  CHECK(b.suspendResident() == kOk && b.residentCollapsed);
  CHECK(b.pst.oppIndex == 0 && b.pst.railOppIndex == 0 && !b.pst.pllDirty && m.pllActiveL == kPllConfigL && m.mxc == 0);
  CHECK(b.resumeResident() == kOk && !b.residentCollapsed);
  CHECK(b.setOpp(5) == kOk && b.pst.oppIndex == 5 && m.pllActiveL == 0x59 && m.mxc == 6);

  // Clean teardown.
  CHECK(b.pst.offWarnings == 0 && b.teardown() == kOk);
  CHECK(m.violations.empty());
}

int main()
{
  testPowerOrder();
  testAhbOff();
  testPowerFaults();
  testFoundRequestedOn();
  testPllFoundRunning();
  testOffWarnings();
  testSharedVotes();
  testNoCmdDb();
  testSecureCalls();
  testFirmwareRefusals();
  testScmFailures();
  testHandshake();
  testBankClaimDuringPowerOn();
  testOwnerAfterPlan();
  testSmmuPlatform();
  testStartFailures();
  testSepFault();
  testArenaMapping();
  testDemandLifetime();
  testRestart();
  testZeroCopyLifecycle();
  testQueues();
  testPackets();
  testSmmuPieces();
  testResidentSleepResume();
  testFwLines();
  testQuietSessionPrepare();
  testOppScaling();
  testRealFirmware();
  if (failures) {
    std::printf("Sm8750Video bring-up host tests: %d failed\n", failures);
    return 1;
  }
  std::printf("Sm8750Video bring-up host tests: all passed\n");
  return 0;
}
