// SPDX-License-Identifier: BSD-2-Clause-Patent
// Origin: https://github.com/lenzhang/UniXNU-xiaomipad8pro commit 3365412ecd7bfe63fd7a7c83e309a25c8bec6119
// The video core brought up once and shared by every session (Linux iris_core_init, iris_hfi_pm_suspend/_resume, iris_core_deinit):
// the SMMU bank and the UC region, power, the firmware through PAS 9, the boot words, MVS0 to hardware mode, the HFI handshake; then each
// session's arena and zero-copy window in the same bank, the clock the sessions need, and the collapse and resume at system sleep.
// A failure captures its evidence, stops PAS, releases the bank with power and the NoC still held, then powers off. An unconfirmed
// quiesce, detach or TLB sync keeps what the core may still write to, and says so. Every wait is bounded.
//
// The Hw (a duck type: the kernel's in Sm8750Video.cpp, the model in tests/bringup_host.cpp): VideoOps.h's rd/wr/delayUs/sleepMs/
// nowUs/note/stage, VideoRpmh.h's rpmhWrite, VideoFirmware.h's firmware, carveout and secure-call members, and:
//   const uint8_t *cmdDb()                  a copy of the AOP command database (CmdDb.h; nullptr when not readable)
//   bool dmaAllocArena(const Dma &d, Arena &a, uint32_t bytes) / void dmaFreeArena(Arena &a)   one session's arena (below)
// The includer declares snprintf (libkern/libkern.h in the kernel, <stdio.h> on the host).
#pragma once
#include <stdint.h>
#include "VideoFirmware.h"
#include "VideoHfi.h"
#include "VideoPower.h"
#include "VideoSmmu.h"
#include "VideoArena.h"
#include "VideoSession.h"
#include "VideoZeroCopy.h"
#include "VideoLoad.h"

namespace sm8750video {

// The core's memory, the owner's: the UC region (kUcBytes) as 4 KiB physical pages and a cacheable coherent CPU view; one zeroed scratch
// page; the table's contiguous 4 KiB pages and their cacheable CPU view.
struct Dma {
  volatile uint32_t *uc = nullptr;
  uint64_t pages[vsmmu::kUcPages] = {};
  uint64_t scratch = 0;
  uint64_t *tables = nullptr;
  uint64_t tablesPa = 0;
};

// One session's arena: the Hw's allocation, its 4 KiB physical pages and the CPU's cacheable view.
struct Arena {
  void *owner = nullptr;
  uint32_t bytes = 0;
  volatile uint8_t *cpu = nullptr;
  uint64_t *pages = nullptr;   // CPU metadata owned with the prepared buffers, not KC static __DATA
};

// A range of the bank's IOVA space handed out first fit in 2 MiB granules, the span of one level-3 table.
template <uint32_t Base, uint32_t End>
struct IovaSpace {
  static constexpr uint32_t kGranule = 1u << 21;
  static constexpr unsigned kCount = (End - Base) / kGranule;
  static_assert(Base % kGranule == 0 && End % kGranule == 0, "whole granules");
  bool used[kCount] = {};
  uint32_t take(uint32_t bytes)
  {
    const unsigned need = unsigned((uint64_t(bytes) + kGranule - 1) / kGranule);
    if (!need || need > kCount) return 0;
    for (unsigned at = 0, run = 0; at < kCount; ++at) {
      run = used[at] ? 0 : run + 1;
      if (run < need) continue;
      for (unsigned i = at + 1 - need; i <= at; ++i) used[i] = true;
      return Base + (at + 1 - need) * kGranule;
    }
    return 0;
  }
  void give(uint32_t iova, uint32_t bytes)
  {
    if (iova < Base || iova >= End) return;
    const unsigned first = (iova - Base) / kGranule, need = unsigned((uint64_t(bytes) + kGranule - 1) / kGranule);
    for (unsigned i = first; i < first + need && i < kCount; ++i) used[i] = false;
  }
};

// What one session holds of the core: its buffers in its arena, its zero-copy window and its share of the budget.
struct Lease {
  session::Layout layout;
  Arena arena;
  zerocopy::Slots extSlots;
  vload::Demand demand;
  bool admitted = false;
};

struct Report {
  int error = kOk, failedStep = 0;
  uint32_t fsr = 0;
  char versionText[kHfiVersionChars] = {};
};

template <class Hw>
class Bringup {
 public:
  explicit Bringup(Hw &hw) : hw(hw), ops(hw), power(ops, res, votes, pst), firmware(ops, fst) {}
  Hw &hw;
  Ops<Hw> ops;
  rpmh::Resources res;
  rpmh::Votes votes;
  PowerState pst;
  Power<Ops<Hw>> power;
  FwState fst;
  Firmware<Ops<Hw>> firmware;
  vsmmu::Plan plan;
  vsmmu::Routed routed;
  vsmmu::Tables tables;
  Dma dma;
  bool dmaHeld = false;
  hfi::Mem mem;
  hfi::Ids ids;
  uint32_t tx[hfi::kBufferWords] = {}, rx[hfi::kBufferWords] = {};
  Report rep;
  hfi::Router router;
  vload::Budget budget;
  Lease *leases[vload::kMaxSessions] = {};
  IovaSpace<session::kArenaBase, uint32_t(kIovaLimit)> arenaIova;
  IovaSpace<vsmmu::kZeroCopyBase, vsmmu::kZeroCopyEnd> zcIova;
  unsigned txEvents = 0, rxEvents = 0, dbgChecks = 0, dbgLines = 0, dbgErrors = 0, msgDrops = 0, watchdogSamples = 0;
  // The firmware's last debug-queue lines: written with a failure, not as they arrive (Linux: dev_dbg()).
  static constexpr unsigned kFwLines = 32, kFwLineBytes = 120;
  char fwLines[kFwLines][kFwLineBytes] = {};
  unsigned fwLineCount = 0;
  uint32_t watchdogSeen = 0;
  int teardownRc = kOk;
  int failure = kOk;   // no session until teardown() has turned the core off
  bool firstHfi = false;
  bool residentCollapsed = false;
  bool domainPowerReady() const { return pst.on && pst.railsUp && pst.busOn && pst.axi0 && power.codecReadable(); }
  void bankTrace(const char *when)
  {
    if (plan.error || plan.bank == ~0u) return;
    const uint64_t cb = kSmmu + plan.cb();
    for (unsigned k = 0; k < 2; ++k)
      hw.note("V3 bank %s group %u sid %#x smr %08x s2cr %08x", when, plan.group[k], vsmmu::kStreams[k],
              ops.rd(kSmmu + vsmmu::smrOffset(plan.group[k])), ops.rd(kSmmu + vsmmu::s2crOffset(plan.group[k])));
    hw.note("V3 bank %s bank %u sctlr %08x cbar %08x cba2r %08x tcr %08x tcr2 %08x", when,
            plan.bank, ops.rd(cb + vsmmu::kSctlr), ops.rd(kSmmu + vsmmu::cbarOffset(plan.bank)),
            ops.rd(kSmmu + vsmmu::cba2rOffset(plan.bank)), ops.rd(cb + vsmmu::kTcr), ops.rd(cb + vsmmu::kTcr2));
    hw.note("V3 bank %s TTBR0 %08x%08x TTBR1 %08x%08x ASID %u mair %08x/%08x", when,
            ops.rd(cb + vsmmu::kTtbr0Hi), ops.rd(cb + vsmmu::kTtbr0Lo), ops.rd(cb + vsmmu::kTtbr1Hi),
            ops.rd(cb + vsmmu::kTtbr1Lo), plan.asid, ops.rd(cb + vsmmu::kMair0), ops.rd(cb + vsmmu::kMair1));
    const vsmmu::Fault f = vsmmu::fault(plan, ops);
    hw.note("V3 bank %s FSR raw %08x fault-bits %08x format %u valid %u FAR %08x%08x FSYNR %08x (invalid is stale)", when,
            f.fsr, f.fsr & vsmmu::kFsrFaults, (f.fsr >> 9) & 3, unsigned((f.fsr & vsmmu::kFsrFaults) != 0), f.farHi, f.farLo, f.fsynr0);
  }
  void queueTrace(const char *when)
  {
    if (!mem.uc) return;
    hw.barrier();
    for (unsigned q = 0; q < hfi::kNumQ; ++q) {
      const uint32_t h = hfi::qhdr(q);
      hw.note("V3 queue %s q%u read %u write %u drop %u rxreq %u txreq %u", when, q, mem.ld(h + hfi::kQRead),
              mem.ld(h + hfi::kQWrite), mem.ld(h + hfi::kQDrop), mem.ld(h + hfi::kQRxReq), mem.ld(h + hfi::kQTxReq));
    }
  }
  void sampleWatchdog(const char *when)
  {
    if (!power.controllerReadable()) {
      hw.note("V3 core %s: MMIO skipped (controller not readable)", when);
      return;
    }
    const uint32_t irq = ops.rd(kIris + kWrapperIntrStatus);
    watchdogSeen |= irq & (1u << 3);
    ++watchdogSamples;
    if (watchdogSeen) hw.note("V9c core %s watchdog observed irq %08x", when, irq);
  }
  void sfrTrace(const char *when)
  {
    if (!mem.uc) return;
    char sfr[160];
    hw.barrier();
    hfi::sfrText(mem, sfr, sizeof sfr);
    hw.note("V3 SFR %s size %u text [%s]", when, mem.ld(kSfrOffset), sfr);
  }
  // Bounds checked before indexing even for a malformed RX; called before the response parser.
  void packetTrace(const char *direction, unsigned seq, const uint32_t *buf, uint32_t bytes)
  {
    // A well-formed message is in the session's binary history; only a malformed one is dumped.
    if (bytes >= kHfiHeaderBytes && !(bytes & 3) && buf[0] == bytes &&
        buf[7] && buf[7] <= (bytes-kHfiHeaderBytes)/kHfiPacketBytes) {
      uint32_t at=kHfiHeaderBytes;
      unsigned n=0;
      for (;n<buf[7] && at<=bytes && bytes-at>=kHfiPacketBytes;++n) {
        const uint32_t size=buf[at/4];
        if (size<kHfiPacketBytes || (size&3) || size>bytes-at) break;
        at+=size;
      }
      if (n==buf[7] && at==bytes) return;
    }
    if (bytes < kHfiHeaderBytes) {
      hw.note("V3 %s %u short header bytes %u word0 %08x", direction, seq, bytes, bytes >= 4 ? buf[0] : 0);
      return;
    }
    hw.note("V3 %s %u header bytes %u size %u session %u id %u reserved %08x/%08x/%08x/%08x packets %u", direction, seq, bytes,
            buf[0], buf[1], buf[2], buf[3], buf[4], buf[5], buf[6], buf[7]);
    uint32_t at = kHfiHeaderBytes;
    for (unsigned p = 0; p < buf[7] && at <= bytes && bytes - at >= kHfiPacketBytes; ++p) {
      const uint32_t *w = buf + at / 4, size = w[0];
      const bool valid = size >= kHfiPacketBytes && !(size & 3) && size <= bytes - at;
      hw.note("V3 %s %u packet %u size %u type %08x flags %08x payload %u port %u id %u reserved %08x/%08x valid %u payload0 %08x",
              direction, seq, p, size, w[1], w[2], w[3], w[4], w[5], w[6], w[7], unsigned(valid), valid && size > kHfiPacketBytes ? w[8] : 0);
      if (!valid) break;
      at += size;
    }
  }

  // ------------------------------------------------------------------------------------------------------------------- run
  // Starts the core from cold; the owner's memory (dma) is reserved.
  int run()
  {
    rep = Report{};
    const uint8_t *db = hw.cmdDb();
    res = rpmh::resources(db);
    if (res.error) {
      hw.note("rpmh: cmd-db %s: %s (error %d): nothing powered", db ? "read" : "not readable", res.missing ? res.missing : "-", res.error);
      return finish(kStepRails, kErrRpmh);
    }
    const int rc = coldStart();
    return finish(rc ? rep.failedStep : kStepDone, rc);
  }
  int finish(int stepNo, int rc)
  {
    rep.error = rc;
    rep.failedStep = rc ? stepNo : 0;
    if (rc) hw.stage(-stepNo, errorName(rc));
    else hw.stage(kStepDone, "done");
    return rc;
  }

  // Keep a bounded, safe snapshot beside every failure.  The snapshot is taken before
  // teardown while the domains that are readable are still clocked; early file/SMMU failures
  // explicitly say that no core MMIO was read.
  void failureRaw(int stepNo, int rc)
  {
    hw.note("failure raw: stage %d rc %d", stepNo, rc);
    if (stepNo >= kStepSmmuPlan && stepNo <= kStepSmmuRoute)
      hw.note("failure raw: smmu idr0 %08x idr1 %08x idr2 %08x scr0 %08x", plan.idr0, plan.idr1, plan.idr2, plan.scr0);
    bool any = false;
    if (power.ccReadable()) {
      any = true;
      hw.note("failure raw: gcc ahb %08x axi0 %08x axi1 %08x; videocc mvs0c-gdsc %08x mvs0-gdsc %08x mvs0c %08x mvs0c-fr %08x mvs0 %08x mvs0-fr %08x",
              ops.rd(kGcc + kGccVideoAhb), ops.rd(kGcc + kGccVideoAxi0), ops.rd(kGcc + kGccVideoAxi1),
              ops.rd(kVideoCc + kCcMvs0cGdsc), ops.rd(kVideoCc + kCcMvs0Gdsc), ops.rd(kVideoCc + kCcMvs0cClk),
              ops.rd(kVideoCc + kCcMvs0cFreerun), ops.rd(kVideoCc + kCcMvs0Clk), ops.rd(kVideoCc + kCcMvs0Freerun));
    }
    if (power.controllerReadable()) {
      any = true;
      hw.note("failure raw: iris ctrl-init %08x ctrl-status %08x core-power %08x core-clock %08x cpu-lpi %08x video-lpi %08x",
              ops.rd(kIris + kCtrlInit), ops.rd(kIris + kCtrlStatus), ops.rd(kIris + kCorePowerStatus), ops.rd(kIris + kCoreClockConfig),
              ops.rd(kIris + kCpuNocLpiStatus), ops.rd(kIris + kAonVideoCtlNocLpiStatus));
    }
    if (power.codecReadable()) {
      any = true;
      hw.note("failure raw: iris codec-power %08x tz-cpu %08x idle0 %08x idle1 %08x idle2 %08x idle3 %08x",
              ops.rd(kIris + kCorePowerStatus), ops.rd(kIris + kTzCpuStatus), ops.rd(kIris + kVcodecIdleStatus),
              ops.rd(kIris + kVcodecIdleStatus + 4), ops.rd(kIris + kVcodecIdleStatus + 8), ops.rd(kIris + kVcodecIdleStatus + 12));
    }
    if (routed.bank) {
      any = true;
      const vsmmu::Fault f = vsmmu::fault(plan, ops);
      hw.note("failure raw: smmu fsr %08x far %08x%08x fsynr0 %08x", f.fsr, f.farHi, f.farLo, f.fsynr0);
    }
    if (!any && stepNo < kStepSmmuPlan) hw.note("failure raw: no powered core MMIO was read at this stage");
  }
  int fail(int stepNo, int rc)
  {
    rep.failedStep = stepNo;
    pst.error = kOk;   // the step is ours, not the power sequence's
    fst.error = kOk;
    return rc;
  }

  // Domain lifetime: resume a collapsed firmware for PAS shutdown, stop DMA, detach with the c5 dependencies still held, synchronize, then
  // drop power. This is also the way out of a failure, as Linux's iris_sys_error_handler: the memory stays for the next run().
  template<class F, class T>
  T withSmmuLock(F operation, T busy)
  {
#ifdef KERNEL
    Sm8750AppsSmmuGuard guard(kLockTag);
    if (!guard.held) return busy;
#else
    (void)busy;
#endif
    return operation();
  }

  int teardown(bool smmuLockHeld = false)
  {
    int un = kOk, faultRc = kOk, offRc = kOk;
    const bool hadPas = fst.loaded || fst.initDone;
    if (hadPas && !pst.on) {
      // Do not repeat HFI/queue commands just to stop the processor. Power and secure resume suffice for PAS shutdown.
      un = power.on();
      if (!un) un = hw.scmRemoteState(kRemoteStateResume) ? kErrScm : kOk;
    }
    sfrTrace("before-teardown");
    if (routed.bank) faultRc = checkFault();
    if (!un && hadPas) {
      if (domainPowerReady()) {
        un = firmware.unload();
        pst.pasUnloaded = true;
      }
      else un = kErrScm;
    }
    hw.note("V3 teardown PAS %s result %d loaded %u init %u", hadPas ? "performed" : "skipped-never-started", un,
            unsigned(fst.loaded), unsigned(fst.initDone));
    const bool touched = routed.bank || routed.group[0] || routed.group[1];
    bool detached = !touched;
    if (!un && touched && domainPowerReady()) {
      hw.stage(kStepSmmuTeardown, "video routes invalid, legal S1 release while power/NoC held");
      auto detach = [&] { return vsmmu::teardown(plan, ops, routed); };
      detached = smmuLockHeld ? detach() : withSmmuLock(detach, false);
      bankTrace("released");
    }
    // No TLB operation after power.off(). Do not withdraw the buses after an unconfirmed detach or quiesce.
    if (!un && detached) {
      offRc = power.off();
      if (!offRc) residentCollapsed = false;
      hw.note("V3 teardown power result %d warnings %u rails %u bus %u controller %u codec %u", offRc, pst.offWarnings,
              unsigned(pst.railsUp), unsigned(pst.busOn), unsigned(pst.ctrlGdsc), unsigned(pst.codecGdsc));
    } else hw.note("V3 teardown dependencies held: PAS %d detached %u power-ready %u", un, unsigned(detached), unsigned(domainPowerReady()));
    teardownRc = un ? un : !detached ? kErrSmmu : offRc ? offRc : faultRc ? faultRc : watchdogSeen ? kErrWatchdog : kOk;
    hw.note("V3 teardown result %d PAS %d power %d smmu %u watchdog %u samples %u", teardownRc, un, offRc,
            unsigned(detached), unsigned(watchdogSeen != 0), watchdogSamples);
    failure = un ? un : !detached ? int(kErrSmmu) : offRc;
    if (!failure) {
      firstHfi = false;
      watchdogSeen = 0;
      rep.fsr = 0;
      rep.error = kOk;
    }
    return failure;
  }
  int startFail(int stepNo, int rc, bool smmuLockHeld = false)
  {
    failureRaw(stepNo, rc);
    sampleWatchdog("failure");
    queueTrace("failure");
    bankTrace("failure");
    sfrTrace("failure");
    printFwLines(hw);
    if (routed.bank) checkFault();   // a fault on the video bank says why the firmware did not answer
    hw.note("V3: %s at step %d: powering everything down", errorName(rc), stepNo);
    failure = rc;
    teardown(smmuLockHeld);
    return fail(stepNo, rc);
  }

  int smmuFail(int stepNo, int rc)
  {
    rep.failedStep = stepNo;
    failureRaw(stepNo, rc);
    return rc;
  }
  // The arena's IOVA, backing and leaf entries; the caller synchronizes the bank's TLB.
  bool mapArena(Lease &l)
  {
    const uint32_t span = l.layout.arenaBytes();
    if (!span || l.arena.cpu) return false;
    const uint32_t iova = arenaIova.take(span);
    if (!iova) return false;
    if (!hw.dmaAllocArena(dma, l.arena, span)) {
      arenaIova.give(iova, span);
      return false;
    }
    l.layout.place(iova, l.arena.cpu);
    if (!session::buildArena(tables, l.layout, l.arena.pages, l.arena.bytes)) {
      (void)unmapArena(l, false);   // never mapped for the firmware: no TLB entry to drop
      return false;
    }
    return true;
  }
  int unmapArena(Lease &l, bool synchronize)
  {
    if (!l.arena.cpu) return kOk;
    session::clearArena(tables, l.layout, l.arena.bytes);
    hw.barrier();
    if (synchronize && routed.bank && !vsmmu::tlbSync(ops, plan.cb())) {
      failure = kErrSmmu;
      return kErrSmmu;
    }
    arenaIova.give(l.layout.iovaBase, l.arena.bytes);
    hw.dmaFreeArena(l.arena);
    l.arena = Arena{};
    l.layout.place(session::kArenaBase, nullptr);
    return kOk;
  }
  // The session's zero-copy window: a slot for every frame it can hold at once, the RAW buffers queued to the firmware and the
  // decoded frames the caller holds (stream::Credits), at most zerocopy::kMaxSlots, from what the other sessions leave.
  bool configureExternalBuffers(Lease &l, uint32_t bufferBytes, unsigned frames)
  {
    if (l.extSlots.window.count) return true;
    const uint64_t stride = (uint64_t(bufferBytes) + 4095ull) & ~4095ull;
    if (!bufferBytes || stride > vsmmu::kZeroCopyBytes) return false;
    unsigned want = frames < zerocopy::kMaxSlots ? frames : zerocopy::kMaxSlots;
    for (; want; --want) {
      const uint64_t bytes = stride * want;
      const uint32_t base = bytes <= vsmmu::kZeroCopyBytes ? zcIova.take(uint32_t(bytes)) : 0;
      if (!base) continue;
      if (!l.extSlots.configure(bufferBytes, base, uint32_t(bytes))) {
        zcIova.give(base, uint32_t(bytes));
        return false;
      }
      return true;
    }
    return false;
  }
  int tryExternalBufferHit(Lease &l, const void *md, uint64_t offset, uint32_t bytes, uint32_t *outIova, int *outSlot)
  {
    if (failure) return failure;
    if (!outIova || !outSlot || !firstHfi || !dmaHeld)
      return kErrArgument;
    uint32_t iova = 0;
    const int slot = l.extSlots.tryHit(md, offset, bytes, &iova);
    if (slot == -2) return 1;
    if (slot < 0) return kErrNoMemory;
    *outIova = iova;
    *outSlot = slot;
    return kOk;
  }
  template <class ReleaseFn>
  int importExternalBuffer(Lease &l, const void *md, uint64_t offset, uint32_t bytes, const uint64_t *pages,
                           unsigned pageCount, void *handle, uint32_t *outIova, int *outSlot,
                           ReleaseFn &&releaseHandle, bool *handleOwned = nullptr)
  {
    zerocopy::Slots &extSlots = l.extSlots;
    if (handleOwned) *handleOwned = false;
    if (failure) return failure;
    if (!firstHfi || !dmaHeld || !domainPowerReady() ||
        !md || !bytes || (bytes & 4095u) || !pages || !pageCount ||
        uint64_t(pageCount) * 4096ull != bytes || !outIova || !outSlot)
      return kErrArgument;
    for (unsigned i = 0; i < pageCount; ++i)
      if ((pages[i] & 4095ull) || !managedPage(pages[i])) return kErrArgument;
    const auto res = extSlots.planBind(md, bytes);
    if (res.status == zerocopy::ReserveStatus::Full) return kErrNoMemory;
    if (res.status == zerocopy::ReserveStatus::Busy) return 1;
    if (res.status == zerocopy::ReserveStatus::Invalid || res.slot < 0)
      return kErrArgument;
    if (res.status == zerocopy::ReserveStatus::Evict) {
      // Unbind invariant: firmware no longer holds evicted slot -> unmap -> barrier -> bank tlbSync -> release.
      vsmmu::unmap(tables, res.evictedIova, res.evictedPages);
      hw.barrier();
      if (!vsmmu::tlbSync(ops, plan.cb())) {
        ++extSlots.tlbFailures;
        failure = kErrSmmu;
        return kErrSmmu;
      }
      extSlots.clearSlot(unsigned(res.slot));
      ++extSlots.evictions;
      ++extSlots.restored;
      if (res.evictedHandle) releaseHandle(res.evictedHandle);
    }
    const uint32_t slotIova = extSlots.window.slotIova(unsigned(res.slot));
    bool mappedOk = true;
    unsigned mappedCount = 0;
    for (; mappedCount < pageCount; ++mappedCount) {
      if (!vsmmu::map(tables, slotIova + 4096u * mappedCount, pages[mappedCount])) {
        mappedOk = false;
        break;
      }
    }
    if (!mappedOk && !mappedCount) return kErrNoMemory;
    bool walkOk = mappedOk;
    for (unsigned i = 0; walkOk && i < pageCount; ++i)
      if (vsmmu::walk(tables, slotIova + 4096u * i) != pages[i]) walkOk = false;
    hw.barrier();
    if (!mappedOk || !walkOk || !vsmmu::tlbSync(ops, plan.cb())) {
      // PTEs were written before map/walk/TLB sync failed; the descriptor stays pinned until the core is off.
      if (mappedOk && walkOk) ++extSlots.tlbFailures;
      extSlots.commit(unsigned(res.slot), md, offset, bytes, mappedCount, handle);
      if (handleOwned) *handleOwned = true;
      failure = kErrSmmu;
      return kErrSmmu;
    }
    extSlots.commit(unsigned(res.slot), md, offset, bytes, pageCount, handle);
    if (handleOwned) *handleOwned = true;
    *outIova = slotIova;
    *outSlot = res.slot;
    return kOk;
  }
  bool releaseExternalBufferInFlight(Lease &l, int slot)
  {
    return slot >= 0 && l.extSlots.releaseInFlight(unsigned(slot));
  }
  // Every binding of the session released; the window itself stays the session's until its lease ends.
  template <class ReleaseFn>
  int unbindAllExternalBuffers(Lease &l, ReleaseFn &&releaseHandle, bool firmwareQuiesced)
  {
    zerocopy::Slots &extSlots = l.extSlots;
    const unsigned active = extSlots.activeCount();
    if (!active) return kOk;
    if (failure && pst.on) {
      extSlots.leaked += active;
      return failure;
    }
    if (!firmwareQuiesced && extSlots.anyInFlight()) return kErrArgument;
    if (firmwareQuiesced) extSlots.markAllIdle();
    for (unsigned i = 0; i < extSlots.window.count && i < zerocopy::kMaxSlots; ++i) {
      const auto &e = extSlots.entries[i];
      if (e.active) vsmmu::unmap(tables, e.iova, e.pages);
    }
    hw.barrier();
    if (domainPowerReady() && !vsmmu::tlbSync(ops, plan.cb())) {
      ++extSlots.tlbFailures;
      extSlots.leaked += active;
      failure = kErrSmmu;
      return kErrSmmu;
    }
    for (unsigned i = 0; i < extSlots.window.count && i < zerocopy::kMaxSlots; ++i) {
      void *h = extSlots.entries[i].active ? extSlots.entries[i].handle : nullptr;
      if (extSlots.entries[i].active) extSlots.clearSlot(i);
      if (h) releaseHandle(h);
    }
    extSlots.restored += active;
    return kOk;
  }
  // iris_vidc.c:62-77 and iris_utils.c:110-145: a session joins the core only within its sessions, frames and rate.
  int admit(Lease &l)
  {
    if (l.admitted) return kErrArgument;
    if (budget.admit(l.demand) != vload::Admit::Ok) return kErrBusy;
    unsigned free = vload::kMaxSessions;
    for (unsigned i = 0; i < vload::kMaxSessions && free == vload::kMaxSessions; ++i)
      if (!leases[i]) free = i;
    if (free == vload::kMaxSessions || !budget.add(&l.demand)) return kErrBusy;
    leases[free] = &l;
    l.admitted = true;
    return kOk;
  }
  unsigned leaseCount() const
  {
    unsigned n = 0;
    for (const Lease *l : leases) n += l != nullptr;
    return n;
  }
  // The lowest operating point that covers every session's cycles.
  int retune()
  {
    if (residentCollapsed || !domainPowerReady()) return kOk;
    return setOpp(vload::oppFor(budget.cycles()));
  }
  int prepareResidentSession(Lease &l)
  {
    if (!firstHfi || !fst.loaded || !dmaHeld || !l.admitted) return kErrHfi;
    if (residentCollapsed) {
      if (const int rc = resumeResident()) return rc;
    }
    if (!domainPowerReady()) return kErrHfi;
    watchdogSeen |= ops.rd(kIris + kWrapperIntrStatus) & (1u << 3);
    ++watchdogSamples;
    if (watchdogSeen) return kErrWatchdog;
    if (const int rc = checkFault()) return rc;
    if (!l.layout.arenaBytes()) return kErrNoMemory;
    // The arena's IOVA or backing not available now: the core's budget, not a fault.
    if (!mapArena(l)) { hw.barrier(); return kErrBusy; }
    hw.barrier();
    // Stage-1 arena PTE updates invalidate only this context bank (Linux arm_smmu_tlb_sync_context).
    if (!vsmmu::tlbSync(ops, plan.cb())) return kErrSmmu;
    if (const int rc = checkFault()) return rc;
    (void)retune();
    return kOk;
  }
  int setOpp(unsigned opp)
  {
    if (failure) return failure;
    if (!domainPowerReady()) return kErrArgument;
    return power.setOpp(opp);
  }
  // The session leaves the core: its budget, its zero-copy window, its arena; the clock follows the sessions that remain.
  int releaseResidentSession(Lease &l)
  {
    if (l.admitted) {
      budget.remove(&l.demand);
      for (auto &p : leases)
        if (p == &l) p = nullptr;
      l.admitted = false;
    }
    if (l.extSlots.window.count) {
      zcIova.give(l.extSlots.window.base, l.extSlots.window.size);
      l.extSlots.window = {};   // an empty window has no slots; configure() clears them for the next one
    }
    const int rc = unmapArena(l, true);
    (void)retune();
    return rc;
  }
  int smmuSetup()
  {
    hw.stage(kStepSmmuTables, "the UC region's memory and our table");
    tables.cpu = dma.tables;
    tables.pa = dma.tablesPa;
    tables.pageCount = vsmmu::kMaxSessionTablePages;
    if (!vsmmu::build(tables, dma.pages, vsmmu::kUcPages, dma.scratch)) {
      hw.note("smmu: a page of the UC region or the table is not a 4 KiB page of XNU's RAM");
      return smmuFail(kStepSmmuTables, kErrSmmu);
    }
    hw.barrier();
    for (unsigned i = 0; i < vsmmu::kWindowPages; ++i) {   // the self-check: every page of the window as the SMMU will walk it
      const uint64_t want = i < vsmmu::kUcPages ? dma.pages[i] : dma.scratch;
      if (vsmmu::walk(tables, kIovaBase + 4096 * i + 0x10) != want + 0x10) {
        hw.note("smmu: the table's walk of IOVA %#x does not give its page", kIovaBase + 4096 * i);
        return smmuFail(kStepSmmuTables, kErrSmmu);
      }
    }
    hw.stage(kStepQueues, "the queue table, three queues and the SFR");
    mem.uc = dma.uc;
    mem.iova = kIovaBase;
    hfi::initQueues(mem);
    hw.barrier();
    return kOk;
  }

  // The caller holds the Apps SMMU lock through bank selection, apply and partial rollback.
  int smmuApply()
  {
    if (!domainPowerReady()) return smmuFail(kStepSmmuRoute, kErrSmmu);
    hw.stage(kStepSmmuPlan, "SMMU: two free groups and a free bank for 0x1940/0x1947");
    plan = vsmmu::plan([this](uint32_t off) { return ops.rd(kSmmu + off); });
    if (plan.error) {
      hw.note("smmu: idr0 %08x idr1 %08x idr2 %08x scr0 %08x: %u groups (%u free), %u banks: %s", plan.idr0, plan.idr1, plan.idr2,
              plan.scr0, plan.groups, plan.freeGroups, plan.banks, plan.error);
      return smmuFail(kStepSmmuPlan, kErrSmmu);
    }
    hw.stage(kStepSmmuRoute, "SMMU: the bank, then the two streams through it");
    if (const char *why = vsmmu::apply(plan, tables.pa, ops, routed)) {
      hw.note("smmu: %s", why);
      return smmuFail(kStepSmmuRoute, kErrSmmu);
    }
    if (checkFault()) return smmuFail(kStepSmmuRoute, kErrFault);
    return kOk;
  }

  void ring() { ops.wr(kIris + kCpuIcSoftInt, kSoftIntH2a); }
  int send(uint32_t bytes, const char *what)
  {
    const unsigned seq = ++txEvents;
    const uint32_t h = hfi::qhdr(hfi::kCmdq), beforeR = mem.ld(h + hfi::kQRead), beforeW = mem.ld(h + hfi::kQWrite);
    packetTrace("TX", seq, tx, bytes);
    const int rc = hfi::write(mem, hfi::kCmdq, tx, bytes, [this] { hw.barrier(); });
    if (rc) {
      hw.note("hfi: %s: %u bytes, header %u, %u packet(s): the command queue has no room", what, bytes, tx[2], tx[7]);
      hw.note("V3 TX %u %s result %d cmd read %u->%u write %u->%u", seq, what, rc, beforeR, mem.ld(h + hfi::kQRead), beforeW, mem.ld(h + hfi::kQWrite));
      return kErrHfi;
    }
    ring();
    return kOk;
  }
  void drainDebug()
  {
    uint32_t bytes = 0;
    char line[kFwLineBytes];
    for (unsigned n = 0; n < 64; ++n) {
      ++dbgChecks;
      const int rc = hfi::read(mem, hfi::kDbgq, rx, sizeof rx, &bytes, [this] { hw.barrier(); });
      if (rc == 1) return;
      if (rc)
        hw.note("V3 DBG read result %d bytes %u size %u level %08x", rc, bytes, bytes >= 4 ? rx[0] : 0, bytes >= 8 ? rx[1] : 0);
      if (rc || !hfi::debugText(rx, bytes, line, sizeof line)) { ++dbgErrors; continue; }
      ++dbgLines;
      char *kept = fwLines[fwLineCount++ % kFwLines];
      for (unsigned i = 0; i < kFwLineBytes && (kept[i] = line[i]); ++i) {}
    }
  }
  // Keep partial INIT/version evidence even when the other answer never arrives.
  int waitFor(hfi::Reply &r, uint32_t ms)
  {
    const uint64_t start = hw.nowUs();
    const uint32_t target = mem.ld(hfi::qhdr(hfi::kCmdq) + hfi::kQWrite);
    unsigned checks = 0;
    bool seenVersion = false;
    int result = kErrHfiTimeout;
    for (;;) {
      ++checks;
      uint32_t bytes = 0;
      for (unsigned n = 0; n < 64; ++n) {
        const uint32_t h = hfi::qhdr(hfi::kMsgq), beforeR = mem.ld(h + hfi::kQRead), beforeW = mem.ld(h + hfi::kQWrite);
        const int rc = hfi::read(mem, hfi::kMsgq, rx, sizeof rx, &bytes, [this] { hw.barrier(); });
        if (rc == 1) break;
        ++rxEvents;
        if (rc)
          hw.note("V3 RX %u result %d bytes %u msg read %u->%u write %u->%u", rxEvents, rc, bytes, beforeR,
                mem.ld(h + hfi::kQRead), beforeW, mem.ld(h + hfi::kQWrite));
        if (rc == -2) { ++msgDrops; continue; }
        if (!rc) packetTrace("RX", rxEvents, rx, bytes);
        if (rc || !hfi::parse(rx, bytes, r)) {
          hw.note("hfi: a malformed message (read %d, %u bytes, word 0 %08x)", rc, bytes, rx[0]);
          result = kErrHfi;
          break;
        }
        if (r.version && !seenVersion) {
          seenVersion = true;
          noteVersion(r);
        }
      }
      drainDebug();
      const uint32_t irq = ops.rd(kIris + kWrapperIntrStatus);
      ++watchdogSamples;
      watchdogSeen |= irq & (1u << 3);
      if (watchdogSeen) { result = kErrWatchdog; break; }
      if (result == kErrHfi) break;
      if (r.sysError) {
        hw.note("hfi: system error %08x (flags %08x)", r.errorType, r.errorFlags);
        result = kErrSysError;
        break;
      }
      if (r.initFailed || r.malformed) { result = kErrHfi; break; }
      const bool consumed = mem.ld(hfi::qhdr(hfi::kCmdq) + hfi::kQRead) == target;
      if (r.initDone && r.version && consumed) { result = kOk; break; }
      if (hw.nowUs() - start >= uint64_t(ms) * 1000) break;
      hw.sleepMs(1);
    }
    if (result) hw.note("V3 wait result %d elapsed %llu us checks %u init %u init-failed %u version %u headers %u packets %u session %u malformed %u drops %u",
            result, (unsigned long long)(hw.nowUs() - start), checks, unsigned(r.initDone), unsigned(r.initFailed), unsigned(r.version),
            r.headers, r.packets, r.sessionHeaders, r.malformed, msgDrops);
    if (dbgErrors || watchdogSeen)
      hw.note("V3 DBG summary checks %u lines %u errors %u watchdog %u samples %u", dbgChecks, dbgLines, dbgErrors,
              unsigned(watchdogSeen != 0), watchdogSamples);
    sampleWatchdog("after-wait");
    return result;
  }
  // The firmware's debug lines of the time before a failure, oldest first: the first `count` slots until the ring wraps,
  // then the `count` lines before the newest.
  template <class Log> void printFwLines(Log &log) const
  {
    const unsigned count = fwLineCount < kFwLines ? fwLineCount : kFwLines;
    for (unsigned i = 0; i < count; ++i) log.note("fw: %s", fwLines[(fwLineCount - count + i) % kFwLines]);
  }
  void noteVersion(const hfi::Reply &r)
  {
    unsigned n = 0;
    while (n < sizeof rep.versionText - 1 && r.text[n]) {
      rep.versionText[n] = r.text[n];
      ++n;
    }
    while (n && rep.versionText[n - 1] == ' ') --n;
    rep.versionText[n] = 0;
  }
  int checkFault()
  {
    const vsmmu::Fault f = vsmmu::fault(plan, ops);
    rep.fsr |= f.fsr & vsmmu::kFsrFaults;
    if (!(f.fsr & vsmmu::kFsrFaults)) return kOk;
    hw.note("V3 fault snapshot bank %u raw %08x format %u far %08x%08x fsynr0 %08x", plan.bank, f.fsr, (f.fsr >> 9) & 3, f.farHi,
            f.farLo, f.fsynr0);
    hw.note("V3 fault syndrome CBFRSYNRA %08x SID %04x (FSYNR0 is not SID)", f.cbfrsynra, f.cbfrsynra & 0xffffu);
    hw.note("smmu: FAULT on the video bank: fsr %08x far %08x%08x fsynr0 %08x", f.fsr, f.farHi, f.farLo, f.fsynr0);
    return kErrFault;
  }
  // The boot words and hardware mode (iris_core_init / iris_hfi_pm_resume after the power-on).
  int bootCore()
  {
    hw.stage(kStepBoot, "the boot words: UC region, queue table, SFR, SPARE_0, CTRL_INIT");
    sampleWatchdog("before-CTRL_INIT");
    uint32_t status = 0;
    const int rc = hfi::boot(ops, kIovaBase, &status);
    hw.stage(kStepCtrlStatus, "CTRL_STATUS");
    if (rc) hw.note("hfi: CTRL_STATUS %08x: %s", status,
            (status & kCtrlStatusErrorMask) == kCtrlStatusErrorUcRegion ? "error 0x4: the UC region is refused"
            : status ? "nonzero status failed the init/error rule" : "no answer in the bounded 100 ms poll");
    sampleWatchdog("after-CTRL_STATUS");
    if (rc) return rc;
    hw.stage(kStepHwMode, "MVS0 GDSC to hardware mode");
    power.hardwareMode();
    const uint32_t gdsc = ops.rd(kVideoCc + kCcMvs0Gdsc);
    if (!(gdsc & kGdscHwControl)) return kErrGdsc;
    return checkFault();
  }
  // iris_vpu_prepare_pc + SET_REMOTE_STATE(0) + the power-off: the firmware stays.
  int collapse()
  {
    hw.stage(kStepPcPrep, "prepare power collapse");
    bool ready = false;
    for (unsigned attempt = 0; attempt < 10 && !ready; ++attempt) {
      const uint32_t s = ops.rd(kIris + kCtrlStatus);
      const uint32_t wfi = ops.rd(kIris + kTzCpuStatus) & 1u;
      if (s & kCtrlStatusPcReady) {
        ready = true;
        break;
      }
      if (!wfi || !(s & kCtrlStatusIdle)) {   // Linux: "skip power collapse" (-EAGAIN), tried again later
        hw.note("hfi: not idle yet (ctrl %08x, wfi %u): collapse tried again in 100 ms", s, wfi);
        hw.sleepMs(100);
        continue;
      }
      if (send(hfi::pcPrep(tx, ids), "SYS_PC_PREP")) return kErrHfi;
      uint32_t ctrl = 0, tz = 0;
      const uint64_t start = hw.nowUs();
      const bool pc = ops.poll(kIris + kCtrlStatus, kCtrlStatusPcReady, kCtrlStatusPcReady, kPcPollUs, kPcStepUs, &ctrl);
      const bool asleep = pc && ops.poll(kIris + kTzCpuStatus, 1, 1, kPcPollUs, kPcStepUs, &tz);
      ready = pc && asleep;
      // The register values of a collapse the firmware did not get ready for are the evidence of kErrPc.
      if (!ready) hw.note("V3 PC poll result %u PC_READY %u WFI %u ctrl %08x tz %08x elapsed %llu us", unsigned(ready), unsigned(pc),
              unsigned(asleep), ctrl, tz, (unsigned long long)(hw.nowUs() - start));
      if (!ready) break;
    }
    if (!ready) return kErrPc;
    sampleWatchdog("PC-ready");
    if (const int rc = checkFault()) return rc;
    if (watchdogSeen) return kErrWatchdog;
    hw.stage(kStepRemoteSuspend, "SET_REMOTE_STATE(0, 0)");
    if (hw.scmRemoteState(kRemoteStateSuspend)) return kErrScm;
    hw.stage(kStepCollapsed, "power off (the firmware stays in the carveout)");
    const int rc = power.off();
    if (rc) return rc;
    return checkFault();
  }
  // iris_hfi_pm_resume: on, SET_REMOTE_STATE(1), the boot words, hardware mode, interframe power collapse.
  int resume()
  {
    hw.stage(kStepResume, "resume: power on");
    int rc = power.on();
    if (rc) return rc;
    hw.stage(kStepRemoteResume, "SET_REMOTE_STATE(1, 0)");
    if (hw.scmRemoteState(kRemoteStateResume)) return kErrScm;
    hw.stage(kStepReboot, "the boot words again (no PAS: the firmware stayed)");
    if ((rc = bootCore())) return rc;
    return send(hfi::interframePowerCollapse(tx, ids), "INTRA_FRAME_POWER_COLLAPSE");
  }
  // Linux iris_vpu_prepare_pc + SET_REMOTE_STATE(0) + iris_vpu_power_off: collapse idle resident VPU on system sleep.
  template <class ReleaseFn>
  int suspendResident(ReleaseFn &&releaseHandle)
  {
    if (!firstHfi || !fst.loaded || residentCollapsed || failure) return kOk;
    // Never unmap L1[1] or power off VPU while firmware still holds an external buffer.
    for (Lease *l : leases)
      if (l && l->extSlots.anyInFlight()) return kErrPc;
    for (Lease *l : leases)
      if (l && l->extSlots.activeCount())
        if (const int zcRc = unbindAllExternalBuffers(*l, releaseHandle, false)) return zcRc;
    const int rc = collapse();
    if (rc == kOk) {
      residentCollapsed = true;
      return kOk;
    }
    // Busy (!WFI / !IDLE -> kErrPc) before SET_REMOTE_STATE/off leaves power untouched (Linux -EAGAIN).
    if (rc == kErrPc) return rc;
    failure = rc;
    return rc;
  }
  int suspendResident() { return suspendResident([](void *) {}); }
  int resumeResident()
  {
    if (!residentCollapsed) return kOk;
    if (failure) return failure;
    for (const Lease *l : leases)
      if (l && l->extSlots.activeCount()) {
        failure = kErrSmmu;
        return kErrSmmu;
      }
    const int rc = resume();
    if (rc == kOk) {
      // Invalidate context-bank TLB on wake so no stale L1[1] mappings survive power collapse.
      hw.barrier();
      if (!vsmmu::tlbSync(ops, plan.cb())) {
        failure = kErrSmmu;
        return kErrSmmu;
      }
      residentCollapsed = false;
      (void)retune();   // at the old clock the core is still up
      return kOk;
    }
    failure = rc;
    return rc;
  }
  int coldStart()
  {
    int rc = smmuSetup();
    if (rc) return startFail(rep.failedStep, rc);
    rc = power.on();
    if (rc) return startFail(pst.failedStep, rc);
    sampleWatchdog("after-power");
    // A bank found before DMA or power setup could already be owned by another driver.
    bool entered = false;
    rc = withSmmuLock([&] {
      entered = true;
      const int applyRc = smmuApply();
      return applyRc ? startFail(rep.failedStep, applyRc, true) : kOk;
    }, int(kErrSmmu));
    if (!entered) hw.note("smmu: Apps SMMU busy");
    if (rc) return entered ? rc : startFail(kStepSmmuPlan, rc);
    if ((rc = firmware.load())) {
      pst.pasUnloaded = true;
      return startFail(fst.failedStep, rc);
    }
    sampleWatchdog("after-PAS");
    if ((rc = bootCore())) return startFail(kStepCtrlStatus, rc);
    hw.stage(kStepHfiSend, "SYS_INIT, IMAGE_VERSION, INTRA_FRAME_POWER_COLLAPSE");
    if ((rc = send(hfi::sysInit(tx, ids), "SYS_INIT (+7 UBWC properties)")) || (rc = send(hfi::imageVersion(tx, ids), "IMAGE_VERSION")) ||
        (rc = send(hfi::interframePowerCollapse(tx, ids), "INTRA_FRAME_POWER_COLLAPSE")))
      return startFail(kStepHfiSend, rc);
    hw.stage(kStepHfiWait, "the answers (1 s)");
    hfi::Reply r;
    if ((rc = waitFor(r, kHfiResponseMs))) return startFail(kStepHfiWait, rc);
    if ((rc = checkFault())) return startFail(kStepHfiWait, rc);
    firstHfi = true;
    hw.note("V5 native core ready: firmware %s", rep.versionText);
    return kOk;
  }
};

}  // namespace sm8750video
