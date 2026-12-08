// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "XnuMemoryFixture.h"
#include "A830Cp.h"
#include "A830Fence.h"
#include "A830HostSched.h"
#include "A830HwInit.h"
#include "A830Profile.h"
#include "A830Regs.h"
#include "Adreno830Status.h"
#include "AdrenoPM4.h"
#include "NativeAdrenoFenceSeq.h"
#include "NativeAdrenoMemory.h"
#include "NativeAdrenoPwrup.h"
#include "NativeAdrenoRing.h"
#include "NativeAdrenoSubmit.h"
#include "NativeAdrenoUserClient.h"
#include "NativeAdrenoVm.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <vector>

#define CHECK(x) do { \
    if (!(x)) { \
        std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); \
        std::exit(1); \
    } \
} while (0)

extern "C" int proc_selfpid(void) { return 2002; }

IOReturn NativeAdrenoQueryCpu4K(NativeAdrenoCpuState *out)
{
    CHECK(out);
    *out = {};
    return kIOReturnSuccess;
}

IOReturn NativeAdrenoMaintainOwnedPages(void *mapping, size_t bytes, NativeAdrenoCacheOperation)
{
    CHECK(mapping && bytes);
    return kIOReturnSuccess;
}

IOReturn NativeAdrenoSetPagesCacheMode(const NativeAdrenoPhysicalSpan *spans, size_t count, bool)
{
    return spans && count ? kIOReturnSuccess : kIOReturnBadArgument;
}

IOReturn NativeAdrenoReassertWriteCombined(const NativeAdrenoPhysicalSpan *spans, size_t count, uint32_t *reset)
{
    return spans && count && reset ? kIOReturnSuccess : kIOReturnBadArgument;
}

IOReturn NativeAdrenoMaintainPhysicalPages(uint64_t physical, size_t bytes, NativeAdrenoCacheOperation op)
{
    if (!physical || !bytes || ((physical | bytes) & 4095) || op > NativeAdrenoInvalidate)
        std::abort();
    return kIOReturnSuccess;
}

namespace {

constexpr size_t kSmmuBytes = 0x40000;
constexpr size_t kContextBank = 0x22000;
constexpr uint64_t kRingIova = 0x100000;
constexpr uint64_t kMemptrsIova = 0x108000;
constexpr uint64_t kWin0Base = 0x800000;
constexpr uint64_t kWin1Base = 0x808000;
constexpr uint64_t kWinSize = 0x8000;

uint32_t gSmmuMmio[kSmmuBytes / 4];
int gSmmuCookie;
ArmSmmu4KStream gRoutes[2] = {{2, 0}, {4, 1}};

int smmuRead32(void *c, size_t at, uint32_t *v)
{
    CHECK(c == &gSmmuCookie && !(at & 3) && at <= kSmmuBytes - 4);
    *v = gSmmuMmio[at / 4];
    return 0;
}

int smmuRead64(void *c, size_t at, uint64_t *v)
{
    CHECK(c == &gSmmuCookie && !(at & 7) && at <= kSmmuBytes - 8);
    std::memcpy(v, gSmmuMmio + at / 4, 8);
    return 0;
}

int smmuWrite32(void *c, size_t at, uint32_t v)
{
    CHECK(c == &gSmmuCookie && !(at & 3) && at <= kSmmuBytes - 4);
    gSmmuMmio[at / 4] = v;
    return 0;
}

int smmuWrite64(void *c, size_t at, uint64_t v)
{
    CHECK(c == &gSmmuCookie && !(at & 7) && at <= kSmmuBytes - 8);
    std::memcpy(gSmmuMmio + at / 4, &v, 8);
    return 0;
}

int smmuBarrier(void *c) { CHECK(c == &gSmmuCookie); return 0; }

struct RingPeer {
    std::vector<uint32_t> regs;
    bool fail_barrier = false;
    uint64_t clock_us = 0;
    RingPeer() : regs(0x10000, 0) {}
};

RingPeer gRingPeer;

int ringWrite(void *c, uint32_t reg, uint32_t v)
{
    auto *p = static_cast<RingPeer *>(c);
    CHECK(reg < p->regs.size());
    p->regs[reg] = v;
    return 0;
}

int ringRead(void *c, uint32_t reg, uint32_t *v)
{
    auto *p = static_cast<RingPeer *>(c);
    CHECK(v && reg < p->regs.size());
    *v = p->regs[reg];
    return 0;
}

int ringBarrier(void *c)
{
    auto *p = static_cast<RingPeer *>(c);
    return p->fail_barrier ? 1 : 0;
}

int ringPublish(void *, const volatile uint32_t *w, size_t bytes)
{
    CHECK(w && bytes && bytes <= 32768 && !(bytes & 3));
    return 0;
}

int ringAcquire(void *, volatile uint32_t *w, size_t bytes)
{
    CHECK(w && bytes >= 8 && bytes <= 4096);
    return 0;
}

uint64_t ringNowUs(void *c) { return static_cast<RingPeer *>(c)->clock_us; }
int ringIdle(void *c) { static_cast<RingPeer *>(c)->clock_us += 1000; return 0; }

struct Rig {
    NativeAdrenoMemory tables;
    ArmSmmu4KLiveArena arena{};
    ArmSmmu4KLiveState smmuState{};
    ArmSmmu4KLiveVisibility vis{};
    ArmSmmu4KIo smmuIo{};
    ArmSmmu4KStreamState streams{};
    ArmSmmu4KStreamResult routeResult{};
    ArmSmmu4KContextConfig ctxCfg{};
    ArmSmmu4KContextImage ctxImg{};
    NativeAdrenoVm vm;
    NativeAdrenoRing ring;
    NativeAdrenoSubmit submit;
    uint32_t ringMem[8192]{};
    uint32_t memptrs[1024]{};
    uint32_t replayStore[NativeAdrenoSubmitReplayStoreWords]{};
    NativeAdrenoRingIo ringIo{&gRingPeer, ringWrite, ringRead, ringBarrier, nullptr, nullptr, nullptr};
    NativeAdrenoRingCache ringCache{&gRingPeer, ringPublish, ringAcquire};
    NativeAdrenoRingClock ringClock{&gRingPeer, ringNowUs, ringIdle};
};

void setupRig(Rig &r)
{
    fixture = MemoryFixture{};
    std::memset(gSmmuMmio, 0, sizeof(gSmmuMmio));
    r.smmuIo = ArmSmmu4KIo{&gSmmuCookie, kSmmuBytes, smmuRead32, smmuRead64, smmuWrite32, smmuWrite64, smmuBarrier};
    gSmmuMmio[0x20 / 4] = (1u << 30) | (1u << 27) | (4u << 9) | 8;
    gSmmuMmio[0x24 / 4] = 0x40000010;
    gSmmuMmio[0x28 / 4] = 0x1433;
    gSmmuMmio[0] = 0x436;
    for (unsigned i = 0; i < 8; ++i)
        gSmmuMmio[(0xc00 + 4 * i) / 4] = 0x20000;
    gSmmuMmio[0x800 / 4] = (1u << 31) | 9;
    gSmmuMmio[0xc00 / 4] = 3;
    gRingPeer = RingPeer{};

    CHECK(r.tables.allocate(32 * 4096, 40, true, 32 * 4096) == kIOReturnSuccess);
    CHECK(NativeAdrenoPrepareSmmuMemory(&r.tables, 32, 40, 0x800000, 65536, 0, 16, &r.arena, &r.smmuState, &r.vis) == kIOReturnSuccess);
    r.ctxCfg = ArmSmmu4KContextConfig{};
    r.ctxCfg.lower = &r.arena.config;
    r.ctxCfg.lower_tables = &r.smmuState.tables;
    r.ctxCfg.id0 = gSmmuMmio[0x20 / 4];
    r.ctxCfg.id2 = gSmmuMmio[0x28 / 4];
    r.ctxCfg.asid = 1;
    r.ctxCfg.coherent_walk = 1;
    r.ctxCfg.continue_after_fault = 1;
    ArmSmmu4KContextConfig actual = r.ctxCfg;
    CHECK(ArmSmmu4KEncodeContext(&actual, &r.ctxImg) == ArmSmmu4KSuccess);
    gSmmuMmio[0x1008 / 4] = r.ctxImg.cbar;
    gSmmuMmio[0x1808 / 4] = r.ctxImg.cba2r;
    gSmmuMmio[kContextBank / 4] = r.ctxImg.sctlr;
    gSmmuMmio[(kContextBank + 0x10) / 4] = r.ctxImg.tcr2;
    gSmmuMmio[(kContextBank + 0x30) / 4] = r.ctxImg.tcr;
    std::memcpy(gSmmuMmio + (kContextBank + 0x20) / 4, &r.ctxImg.ttbr0, 8);
    std::memcpy(gSmmuMmio + (kContextBank + 0x28) / 4, &r.ctxImg.ttbr1, 8);
    gSmmuMmio[(kContextBank + 0x38) / 4] = r.ctxImg.mair0;
    CHECK(ArmSmmu4KAttachStreams(&r.smmuIo, &r.streams, gRoutes, 2, 2, &r.ctxCfg, &r.routeResult) == ArmSmmu4KSuccess);

    NativeAdrenoVmRegion lower = {&r.tables, &r.arena, &r.smmuState};
    CHECK(r.vm.attach(&r.smmuIo, &r.ctxCfg, &r.streams, &lower, nullptr, 32, 1000) == kIOReturnSuccess);
    r.vm.setFenceSource(&r.memptrs[1]);
    CHECK(r.ring.attach(&r.ringIo, &r.ringCache, r.ringMem, sizeof(r.ringMem), kRingIova,
                        r.memptrs, sizeof(r.memptrs), kMemptrsIova) == kIOReturnSuccess);
    CHECK(r.submit.attach(&r.vm, &r.ring) == kIOReturnSuccess);
    CHECK(r.submit.attachReplayStore(r.replayStore, sizeof(r.replayStore) / sizeof(r.replayStore[0])) == kIOReturnSuccess);
}

void teardownRig(Rig &r)
{
    CHECK(r.submit.detach() == kIOReturnSuccess);
    CHECK(r.ring.detach() == kIOReturnSuccess);
    CHECK(r.vm.detach() == kIOReturnSuccess);
    CHECK(r.tables.retireAfterQuiescence() == kIOReturnSuccess);
    CHECK(r.tables.release() == kIOReturnSuccess);
    CHECK(fixture.live.empty() && fixture.metadata.empty() && !fixture.multi_live);
}

uint64_t allocAndMap(NativeAdrenoUserClient &uc, uint64_t iova, uint64_t bytes = 4096)
{
    NativeAdrenoAbiBoAlloc alloc{bytes, 12, 0};
    NativeAdrenoAbiBoAllocReply ar{};
    CHECK(uc.allocBo(&alloc, &ar) == kIOReturnSuccess);
    NativeAdrenoAbiBoMap map{ar.handle, iova, 3, 0, 2, 0};
    NativeAdrenoAbiBoMapReply mr{};
    CHECK(uc.mapBo(&map, &mr) == kIOReturnSuccess);
    return ar.handle;
}

uint32_t submitBo(NativeAdrenoUserClient &uc, uint64_t handle, uint64_t iova)
{
    NativeAdrenoAbiSubmit req{};
    req.buffer_count = 1;
    req.buffers[0] = {handle, iova, 64};
    NativeAdrenoAbiSubmitReply rep{};
    CHECK(uc.submit(&req, &rep, nullptr) == kIOReturnSuccess);
    return uint32_t(rep.fence);
}

void testFenceRollover()
{
    CHECK(NativeAdrenoNextFence(UINT32_MAX - 1) == UINT32_MAX);
    CHECK(NativeAdrenoNextFence(UINT32_MAX) == 1u);
    CHECK(NativeAdrenoNextFence(1u) == 2u);
    CHECK(NativeAdrenoFenceDistance(UINT32_MAX - 1, UINT32_MAX) == 1u);
    CHECK(NativeAdrenoFenceDistance(UINT32_MAX - 1, 1u) == 2u);
    CHECK(NativeAdrenoFenceDistance(UINT32_MAX, 2u) == 2u);
    CHECK(NativeAdrenoFenceBack(2u, 1u) == 1u);
    CHECK(NativeAdrenoFenceBack(2u, 2u) == UINT32_MAX);
    CHECK(NativeAdrenoFenceBack(1u, 1u) == UINT32_MAX);

    Rig r;
    setupRig(r);

    NativeAdrenoUserClient ucA, ucB;
    CHECK(ucA.open(NativeAdrenoAbiVersion, &r.vm, &r.submit, &r.ring, 32, 36) == kIOReturnSuccess);
    CHECK(ucB.open(NativeAdrenoAbiVersion, &r.vm, &r.submit, &r.ring, 32, 36) == kIOReturnSuccess);
    CHECK(ucA.setScope(0, kWin0Base, kWinSize) == kIOReturnSuccess);
    CHECK(ucB.setScope(1 * NativeAdrenoAbiMaxQueues, kWin1Base, kWinSize) == kIOReturnSuccess);

    const uint64_t boA = allocAndMap(ucA, kWin0Base);
    const uint64_t boB = allocAndMap(ucB, kWin1Base);

    r.ring.seedFence(UINT32_MAX - 1);
    CHECK(r.ring.issuedFence(UINT32_MAX - 1));
    CHECK(!r.ring.issuedFence(0));
    CHECK(!r.ring.issuedFence(1));

    // Submit UINT32_MAX, 1 (skipping 0), and 2 across the 32-bit wrap boundary.
    CHECK(submitBo(ucA, boA, kWin0Base) == UINT32_MAX);
    CHECK(submitBo(ucA, boA, kWin0Base) == 1u);
    CHECK(r.ring.issuedFence(UINT32_MAX) && r.ring.issuedFence(1u) && !r.ring.issuedFence(0) && !r.ring.issuedFence(2u));
    CHECK(submitBo(ucB, boB, kWin1Base) == 2u);
    CHECK(r.ring.outstanding() == 3u);
    CHECK(ucA.validateWaitFence(UINT32_MAX) == kIOReturnSuccess);
    CHECK(ucA.validateWaitFence(1u) == kIOReturnSuccess);
    CHECK(ucA.validateWaitFence(2u) == kIOReturnSuccess);
    CHECK(ucA.validateWaitFence(3u) == kIOReturnBadArgument);

    NativeAdrenoRangeMask mask = 0;
    CHECK(r.submit.rangesInFlight(UINT32_MAX - 1, 2u, &mask) == kIOReturnSuccess);
    CHECK(mask == (NativeAdrenoRangeBit(0) | NativeAdrenoRangeBit(1)));

    // Complete UINT32_MAX, then halt at fence 1 (culprit) with fence 2 still in flight across wrap.
    r.memptrs[1] = UINT32_MAX;
    CHECK(r.submit.halt(nullptr, nullptr) == kIOReturnSuccess);
    NativeAdrenoSubmitPlan plan{};
    CHECK(r.submit.plan(true, &plan) == kIOReturnSuccess);
    CHECK(plan.mode == NativeAdrenoSubmitPlanReplay);
    CHECK(plan.fallback == NativeAdrenoSubmitFallbackNone);
    CHECK(plan.culprit_fence == 1u);
    CHECK(plan.culprit_context == ucA.context());
    CHECK(plan.restart == 1u);
    CHECK(plan.replay_ranges == NativeAdrenoRangeBit(1));

    // Ring recovery barrier failure must poison the ring and refuse further submits.
    gRingPeer.fail_barrier = true;
    uint32_t last = 0;
    CHECK(r.ring.recover(&last, &plan.restart) == kIOReturnIOError);
    CHECK(r.ring.poisoned() && last == 0);
    gRingPeer.fail_barrier = false;

    uint32_t replayed = 0;
    CHECK(r.ring.recover(&last, &plan.restart) == kIOReturnSuccess && last == 2u);
    CHECK(r.submit.replay(&replayed) == kIOReturnSuccess && replayed == 1u);
    r.submit.resume();

    // Complete fence 2, retire and confirm last_use is cleared on the idle BO.
    r.memptrs[1] = 2u;
    CHECK(r.ring.wait(2u, &r.ringClock, 0, nullptr) == NativeAdrenoRingFenceComplete);
    CHECK(r.submit.wait(2u, &r.ringClock, 0) == kIOReturnSuccess);
    CHECK(r.vm.lastUse(boA) == 0 && r.vm.lastUse(boB) == 0);

    // Queue meter & attribution across UINT32_MAX -> 1 -> 2.
    a830HostRunCalls(false);
    A830Fence fence;
    A830FenceConfig fcfg{};
    fcfg.memptrs = r.memptrs;
    adreno830_status = {};
    r.memptrs[1] = UINT32_MAX - 1;
    CHECK(fence.start(fcfg) == kIOReturnSuccess);
    const uint64_t t0 = 100000000ull;
    const uint64_t ms = 1000000ull;
    fence.queueSubmitted(UINT32_MAX, t0, NativeAdrenoRingSourceExternal);
    fence.queueSubmitted(1u, t0 + ms, NativeAdrenoRingSourceExternal);
    fence.queueSubmitted(2u, t0 + 2 * ms, NativeAdrenoRingSourceRender);
    r.memptrs[1] = 1u;
    fence.queueCompleted(t0 + 10 * ms, false);
    r.memptrs[1] = 2u;
    fence.queueCompleted(t0 + 12 * ms, false);
    Adreno830StatusQueue q{};
    fence.takeQueueAt(&q, t0 + 13 * ms);
    CHECK(adreno830_status.retired == 3);
    CHECK(fence.queueSeen() == 2u);
    CHECK(q.ext_jobs == 2 && q.rs_jobs == 1 && q.fw_jobs == 1);
    CHECK(q.fw_max_us >= 8000);
    fence.stopWatchdog();
    a830HostShutdown();

    CHECK(ucA.releaseAll(&r.ringClock, 0) == kIOReturnSuccess);
    CHECK(ucB.releaseAll(&r.ringClock, 0) == kIOReturnSuccess);
    teardownRig(r);
}

std::atomic<unsigned> gPrepCalls{0};
volatile uint32_t gCancelFlag = 0;

IOReturn cancelAfterFirstPrepare(size_t)
{
    if (gPrepCalls.fetch_add(1, std::memory_order_acq_rel) == 0) {
        __atomic_store_n(&gCancelFlag, 1u, __ATOMIC_RELEASE);
    }
    return kIOReturnSuccess;
}

void testWireCancellation()
{
    for (unsigned workers : {0u, 2u}) {
        fixture = MemoryFixture{};
        fixture.mode = ScatterUnlessContiguous;
        fixture.prepare_hook = cancelAfterFirstPrepare;
        native_adreno_wire_workers = workers;
        gPrepCalls.store(0, std::memory_order_relaxed);
        __atomic_store_n(&gCancelFlag, 0u, __ATOMIC_RELEASE);

        NativeAdrenoMemory mem;
        const IOReturn r = ([&]{ mem.setCancel(&gCancelFlag); IOReturn r = mem.allocateUser(4u << 20, 40, 4u << 20, true); mem.setCancel(nullptr); return r; })();
        CHECK(r == kIOReturnAborted);
        CHECK(mem.lastFailure().status == kIOReturnAborted);
        if (workers == 0u)
            CHECK(fixture.prepared == 1u);
        CHECK(fixture.live.empty() && fixture.metadata.empty() && !fixture.multi_live);
    }

    // First part failure aborts queued remaining parts under wire workers.
    {
        fixture = MemoryFixture{};
        fixture.mode = ScatterUnlessContiguous;
        fixture.prepare_fail_at = 1;
        native_adreno_wire_workers = 2;
        fixture.prepare_ns_per_page = 50;
        NativeAdrenoMemory mem;
        const IOReturn r = mem.allocateUser(8u << 20, 40, 8u << 20, true);
        CHECK(r == kIOReturnIOError);
        CHECK(fixture.live.empty() && fixture.metadata.empty() && !fixture.multi_live);
    }

    // UserClient allocBo honors allocation_cancel_ before publishing any BO.
    Rig r;
    setupRig(r);
    NativeAdrenoUserClient uc;
    CHECK(uc.open(NativeAdrenoAbiVersion, &r.vm, &r.submit, &r.ring, 32, 36) == kIOReturnSuccess);
    CHECK(uc.setScope(0, kWin0Base, kWinSize) == kIOReturnSuccess);
    volatile uint32_t cancel = 1;
    uc.setAllocationCancel(&cancel);
    NativeAdrenoAbiBoAlloc req{4096, 12, 0};
    NativeAdrenoAbiBoAllocReply rep{};
    CHECK(uc.allocBo(&req, &rep) == kIOReturnAborted);
    CHECK(rep.handle == 0);
    uc.setAllocationCancel(nullptr);
    CHECK(uc.releaseAll(&r.ringClock, 0) == kIOReturnSuccess);
    teardownRig(r);
}

struct CpModel {
    std::map<uint32_t, uint32_t> regs;
    std::map<std::pair<uint32_t, uint32_t>, uint32_t> piped;
    std::set<uint32_t> pipeRegs;
    std::map<uint32_t, uint32_t> forced;
    uint32_t aperture = 0;
    uint32_t failReadReg = 0xffffffffu;
    uint32_t ringMem[8192]{}, memptrs[1024]{};
};

CpModel gCp;

uint32_t pipeOf(uint32_t ap) { return (ap >> 12) & 0xfu; }

int cpIoWrite(void *, uint32_t reg, uint32_t v)
{
    if (reg == A8XX_CP_APERTURE_CNTL_HOST) {
        gCp.aperture = v;
        return 0;
    }
    const uint32_t pipe = pipeOf(gCp.aperture);
    if (gCp.pipeRegs.count(reg))
        gCp.piped[{pipe, reg}] = v;
    else
        gCp.regs[reg] = v;
    return 0;
}

int cpIoRead(void *, uint32_t reg, uint32_t *v)
{
    if (reg == gCp.failReadReg)
        return 1;
    if (auto it = gCp.forced.find(reg); it != gCp.forced.end()) {
        *v = it->second;
        return 0;
    }
    if (reg == A8XX_RBBM_CGC_P2S_STATUS) { *v = 1u; return 0; }
    const uint32_t pipe = pipeOf(gCp.aperture);
    if (gCp.pipeRegs.count(reg)) {
        auto it = gCp.piped.find({pipe, reg});
        *v = it != gCp.piped.end() ? it->second : 0;
    } else {
        auto it = gCp.regs.find(reg);
        *v = it != gCp.regs.end() ? it->second : 0;
    }
    return 0;
}

int cpIoBarrier(void *) { return 0; }
void cpIoSleep(void *, uint32_t) {}
void cpIoDelay(void *, uint32_t) {}
uint64_t cpIoNow(void *) { return 0; }
void cpIoLock(void *) {}
void cpIoUnlock(void *) {}
IOReturn cpSmmuLpac(void *, uint32_t *readback) { *readback = 0x300; return kIOReturnSuccess; }
void cpSmmuSticky(void *) {}

void resetCpModel()
{
    adreno830_profile_value = A830ProfileDesign;
    gCp = CpModel{};
    for (uint32_t i = 0; i < A830_HWINIT_NONCTXT_COUNT; ++i) {
        if (A830HwInitNonctxt[i].pipes & ~1u)
            gCp.pipeRegs.insert(A830HwInitNonctxt[i].offset);
    }
    for (uint32_t i = 0; i < A830_HWINIT_DYN_COUNT; ++i)
        gCp.pipeRegs.insert(A830HwInitDynPwrup[i].offset);
    for (uint32_t reg : {0x8700u, 0x8e08u, 0x8f00u, 0x84du, 0x84eu, 0x84fu, 0x8b0u, 0x8b3u, 0x8b4u, 0x8b7u, 0x8b8u,
                         0x8b9u, 0x8bbu, 0x8f0u, 0x8f1u, 0x8e50u, 0x900u, 0x901u, 0x902u, 0x904u, 0x905u, 0x906u})
        gCp.pipeRegs.insert(reg);
    for (uint32_t i = 0; i < 16; ++i)
        gCp.pipeRegs.insert(0x8a0u + i);
}

void testGbifScacheReadback()
{
    const A830CpIo cpio{nullptr, cpIoWrite, cpIoRead, cpIoBarrier, cpIoSleep, cpIoDelay, cpIoNow, cpIoLock, cpIoUnlock};
    const A830CpSmmu smmu{nullptr, cpSmmuLpac, cpSmmuSticky};
    const NativeAdrenoRingIo rio{nullptr, cpIoWrite, cpIoRead, cpIoBarrier, nullptr, nullptr, nullptr};
    const NativeAdrenoRingCache rcache{nullptr, ringPublish, ringAcquire};

    for (uint32_t bad : {0u, uint32_t(A8XX_GBIF_SCACHE_CNTL1), uint32_t(A8XX_GBIF_SCACHE_CNTL0)}) {
        resetCpModel();
        NativeAdrenoRing ring;
        A830Cp cp;
        CHECK(ring.attach(&rio, &rcache, gCp.ringMem, sizeof(gCp.ringMem), kRingIova,
                          gCp.memptrs, sizeof(gCp.memptrs), kMemptrsIova) == kIOReturnSuccess);
        CHECK(cp.attach(&cpio, &ring, &smmu) == kIOReturnSuccess);
        A830HwInitConfig cfg = A830HwInitDefaults();
        cfg.llcc_scid = 9;
        if (bad)
            gCp.forced[bad] = 0x10u;
        CHECK(cp.hwInit(cfg) == (bad ? kIOReturnIOError : kIOReturnSuccess));
        CHECK(cp.record().scache_valid == 3u);
        CHECK(cp.record().scache_cntl1 == (bad == A8XX_GBIF_SCACHE_CNTL1 ? 0x10u : A8XX_GBIF_SCACHE_CNTL1_SCID(9)));
        CHECK(cp.record().scache_cntl0 == (bad == A8XX_GBIF_SCACHE_CNTL0 ? 0x10u : A8XX_GBIF_SCACHE_CNTL0_SCID(9)));
        if (bad) {
            CHECK(cp.failure().step == A830CpStepScache);
            CHECK(cp.failure().reason == A830ReasonReadback);
            CHECK(cp.failure().reg == A830_GPU_REG_PHYS(bad));
        }
        CHECK(cp.hwInit(A830HwInitDefaults()) == kIOReturnSuccess);
        CHECK(cp.record().scache_valid == 0u);
        CHECK(ring.detach() == kIOReturnSuccess);
    }

    resetCpModel();
    NativeAdrenoRing ring;
    A830Cp cp;
    CHECK(ring.attach(&rio, &rcache, gCp.ringMem, sizeof(gCp.ringMem), kRingIova,
                      gCp.memptrs, sizeof(gCp.memptrs), kMemptrsIova) == kIOReturnSuccess);
    CHECK(cp.attach(&cpio, &ring, &smmu) == kIOReturnSuccess);
    A830HwInitConfig cfg = A830HwInitDefaults();
    cfg.llcc_scid = 9;
    gCp.failReadReg = A8XX_GBIF_SCACHE_CNTL1;
    CHECK(cp.hwInit(cfg) == kIOReturnIOError);
    CHECK(cp.failure().step == A830CpStepScache);
    CHECK(cp.failure().reg == A830_GPU_REG_PHYS(A8XX_GBIF_SCACHE_CNTL1));
    CHECK(cp.record().scache_valid == 1u);
    CHECK(cp.record().scache_cntl0 == A8XX_GBIF_SCACHE_CNTL0_SCID(9));
    CHECK(ring.detach() == kIOReturnSuccess);
}

}  // namespace

int main()
{
    testFenceRollover();
    testWireCancellation();
    testGbifScacheReadback();
    std::printf("PASS: gpu error-contract (fence rollover UINT32_MAX->1, wire cancellation, GBIF scache readback)\n");
    return 0;
}
