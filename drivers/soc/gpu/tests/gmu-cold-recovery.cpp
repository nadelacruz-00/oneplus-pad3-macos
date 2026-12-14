// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "A830Gmu.h"
#include "A830PowerState.h"
#include "A830Recovery.h"
#include "A830Regs.h"
#include "Adreno830Status.h"
#include "Sm8750GpuPower.h"
#include "A830Suspend.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#define CHECK(x) do { \
    if (!(x)) { \
        std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); \
        std::exit(1); \
    } \
} while (0)

int Sm8750RpmhWriteActive(const Sm8750RpmhIo *, const Sm8750RpmhCmd *, unsigned, uint32_t, Sm8750RpmhResult *) { return 0; }
int Sm8750RpmhArcLevel(const Sm8750RpmhArc *, uint32_t, uint32_t *) { return 0; }
IOReturn A830GmuFirmware::load(const A830GmuBlocks &, A830GmuIo &, NativeAdrenoGmuMemory &, unsigned)
{
    return kIOReturnSuccess;
}
uint32_t A830GmuFirmware::tcmOffset(uint32_t) { return 0; }
IOReturn A830GmuFirmware::checkItcm(const A830GmuBlocks &, A830GmuIo &, uint32_t *) { return kIOReturnSuccess; }

namespace {

constexpr uint32_t kGxGdscrOff = uint32_t(A830_GX_GDSCR_PHYS - A830_GMU_PHYS);
constexpr uint32_t kGxCfgGdscrOff = uint32_t(A830_GX_CFG_GDSCR_PHYS - A830_GMU_PHYS);
constexpr uint32_t kCxCfgGdscr = 0x9084u;
constexpr uint32_t kGdscPowerDownComplete = 1u << 15;

void testSm8750PowerOffRejectsAllOnes()
{
    struct RegCtx {
        std::map<std::pair<uint32_t, uint32_t>, uint32_t> regs;
    } ctx;

    Sm8750GpuPowerIo io{};
    io.cookie = &ctx;
    io.read32 = [](void *c, unsigned b, uint32_t off, uint32_t *val) -> int {
        auto &m = static_cast<RegCtx *>(c)->regs;
        auto it = m.find({uint32_t(b), off});
        *val = it == m.end() ? 0u : it->second;
        return 0;
    };
    io.write32 = [](void *c, unsigned b, uint32_t off, uint32_t val) -> int {
        static_cast<RegCtx *>(c)->regs[{uint32_t(b), off}] = val;
        return 0;
    };
    io.delay_us = [](void *, unsigned) -> int { return 0; };

    /* 1. All-ones CX CFG_GDSCR must flag Sm8750GpuOffCxStillOn (unclocked block read). */
    ctx.regs[{uint32_t(Sm8750GpuGpuCc), kCxCfgGdscr}] = UINT32_MAX;
    Sm8750GpuPowerTrace trace{};
    CHECK(Sm8750GpuPowerOff(&io, &trace) == Sm8750GpuPowerOk);
    CHECK((trace.warnings & Sm8750GpuOffCxStillOn) != 0);

    /* 2. Valid POWER_DOWN_COMPLETE bit 15 clears Sm8750GpuOffCxStillOn. */
    ctx.regs[{uint32_t(Sm8750GpuGpuCc), kCxCfgGdscr}] = kGdscPowerDownComplete;
    trace = {};
    CHECK(Sm8750GpuPowerOff(&io, &trace) == Sm8750GpuPowerOk);
    CHECK((trace.warnings & Sm8750GpuOffCxStillOn) == 0);

    std::puts("PASS: Sm8750GpuPowerOff rejects 0xFFFFFFFF and accepts real POWER_DOWN_COMPLETE");
}

struct FakeGmuBus {
    uint8_t gmuWindow[0x50000]{};
    std::vector<int> votes;
    uint32_t reads = 0;
    uint32_t collapseAfterReads = 2;
    bool allOnesCfg = false;
    bool neverComplete = false;
    uint64_t now = 1000;
};

int gmuRead32(void *c, unsigned win, uint32_t off, uint32_t *v)
{
    auto *b = static_cast<FakeGmuBus *>(c);
    if (win != A830GmuWindowGmu || off + 4 > sizeof(b->gmuWindow))
        return 1;
    if (off == kGxCfgGdscrOff) {
        if (b->allOnesCfg) {
            *v = UINT32_MAX;
            return 0;
        }
        ++b->reads;
        if (!b->neverComplete && b->reads >= b->collapseAfterReads) {
            uint32_t cur = 0;
            std::memcpy(&cur, b->gmuWindow + kGxCfgGdscrOff, 4);
            cur |= kGdscPowerDownComplete;
            std::memcpy(b->gmuWindow + kGxCfgGdscrOff, &cur, 4);
        }
    }
    std::memcpy(v, b->gmuWindow + off, 4);
    return 0;
}

int gmuWrite32(void *c, unsigned win, uint32_t off, uint32_t v)
{
    auto *b = static_cast<FakeGmuBus *>(c);
    if (win != A830GmuWindowGmu || off + 4 > sizeof(b->gmuWindow))
        return 1;
    std::memcpy(b->gmuWindow + off, &v, 4);
    return 0;
}

void testGmuCollapseGxForCxOff()
{
    auto bus = std::make_unique<FakeGmuBus>();

    A830Gmu gmu;
    CHECK(gmu.collapseGxForCxOff() == kIOReturnNotReady);

    A830GmuIo gio{};
    gio.cookie = bus.get();
    gio.read32 = gmuRead32;
    gio.write32 = gmuWrite32;
    gio.barrier = [](void *) {};

    A830GmuOs gos{};
    gos.cookie = bus.get();
    gos.now_us = [](void *c) { return static_cast<FakeGmuBus *>(c)->now; };
    gos.sleep_us = [](void *c, uint32_t us) { static_cast<FakeGmuBus *>(c)->now += us; };
    gos.delay_us = [](void *c, uint32_t us) { static_cast<FakeGmuBus *>(c)->now += us; };

    A830GmuHooks hooks{};
    hooks.cookie = bus.get();
    hooks.gx_cookie = bus.get();
    hooks.gx_vote = [](void *c, int on) -> int {
        static_cast<FakeGmuBus *>(c)->votes.push_back(on);
        return 0;
    };

    A830GmuConfig cfg{};
    A830GmuDefaultConfig(&cfg);
    CHECK(gmu.bind(gio, gos, cfg, nullptr, nullptr, &hooks) == kIOReturnSuccess);

    /* 1. Already collapsed: no GX host vote needed. */
    uint32_t down = kGdscPowerDownComplete;
    std::memcpy(bus->gmuWindow + kGxCfgGdscrOff, &down, 4);
    bus->votes.clear();
    CHECK(gmu.collapseGxForCxOff() == kIOReturnSuccess);
    CHECK(bus->votes.empty());

    /* 2. GX still on: votes 1, writes SW_COLLAPSE, polls POWER_DOWN_COMPLETE, votes 0. */
    std::memset(bus->gmuWindow, 0, sizeof(bus->gmuWindow));
    bus->reads = 0;
    bus->collapseAfterReads = 3;
    bus->votes.clear();
    CHECK(gmu.collapseGxForCxOff() == kIOReturnSuccess);
    CHECK(bus->votes == (std::vector<int>{1, 0}));
    uint32_t gdscr = 0;
    std::memcpy(&gdscr, bus->gmuWindow + kGxGdscrOff, 4);
    CHECK((gdscr & SM8750_GDSC_SW_COLLAPSE) != 0);

    /* 3. Timeout waiting for POWER_DOWN_COMPLETE: still drops host GX vote. */
    std::memset(bus->gmuWindow, 0, sizeof(bus->gmuWindow));
    bus->reads = 0;
    bus->neverComplete = true;
    bus->votes.clear();
    CHECK(gmu.collapseGxForCxOff() == kIOReturnTimeout);
    CHECK(bus->votes == (std::vector<int>{1, 0}));
    bus->neverComplete = false;

    /* 4. Unclocked 0xFFFFFFFF read: fails immediately with IOError. */
    bus->allOnesCfg = true;
    bus->votes.clear();
    CHECK(gmu.collapseGxForCxOff() == kIOReturnIOError);
    CHECK(bus->votes.empty());

    std::puts("PASS: A830Gmu::collapseGxForCxOff votes GX, asserts SW_COLLAPSE, always unvotes, rejects 0xFFFFFFFF");
}

struct ColdHarness {
    A830PowerState power;
    A830Recovery rec;
    uint32_t regs[0x40000]{};
    uint64_t nowNs = 1000000;
    std::vector<std::string> calls;
    std::vector<uint8_t> gates;
    bool cxAccessibleVal = true;
    bool lastGmuStartCxLost = false;
    IOReturn forceOffResult = kIOReturnSuccess;
    IOReturn prepareCollapseResult = kIOReturnSuccess;
    IOReturn cxPowerOffResult = kIOReturnSuccess;
    uint32_t cxPowerOffWarnings = 0;
    uint32_t gmuReads = 0;
    uint32_t retiredSeqno = 9;
    bool cxLostFoundVal = false;

    void setup(uint32_t drainUs = 1000, uint8_t slumber = A830SlumberOff)
    {
        std::memset(regs, 0, sizeof(regs));
        nowNs = 1000000;
        calls.clear();
        gates.clear();
        cxAccessibleVal = true;
        lastGmuStartCxLost = false;
        forceOffResult = kIOReturnSuccess;
        prepareCollapseResult = kIOReturnSuccess;
        cxPowerOffResult = kIOReturnSuccess;
        cxPowerOffWarnings = 0;
        gmuReads = 0;
        retiredSeqno = 9;
        cxLostFoundVal = false;
        adreno830_status = Adreno830Status{};

        A830PowerIo io{this,
            [](void *c, uint8_t win, uint32_t off) -> uint32_t {
                auto *h = static_cast<ColdHarness *>(c);
                if (win == A830PowerWinGmu) ++h->gmuReads;
                if (win == A830PowerWinGpu && off == A830_GPU_REG_BYTE(A8XX_GBIF_HALT_ACK))
                    return h->regs[A830_GPU_REG_BYTE(A8XX_GBIF_HALT) & 0x3ffffu];
                if (win == A830PowerWinGpu && off == A830_GPU_REG_BYTE(A8XX_RBBM_GBIF_HALT_ACK))
                    return h->regs[A830_GPU_REG_BYTE(A8XX_RBBM_GBIF_HALT) & 0x3ffffu];
                return h->regs[off & 0x3ffffu];
            },
            [](void *c, uint8_t, uint32_t off, uint32_t v) {
                static_cast<ColdHarness *>(c)->regs[off & 0x3ffffu] = v;
            },
            [](void *) {}};
        A830PowerEnv env{this,
            [](void *c) { return static_cast<ColdHarness *>(c)->nowNs; },
            [](void *c, uint32_t us) { static_cast<ColdHarness *>(c)->nowNs += uint64_t(us) * 1000; },
            [](void *c, uint32_t us) { static_cast<ColdHarness *>(c)->nowNs += uint64_t(us) * 1000; },
            [](void *) {}, [](void *) {}, [](void *, uint64_t) {}, [](void *) {},
            [](void *, void (*)(void *), void *) -> IOReturn { return kIOReturnSuccess; },
            [](void *c, const void *, bool (*ready)(void *), void *a, uint64_t deadline) {
                auto *h = static_cast<ColdHarness *>(c);
                if (!ready(a) && deadline > h->nowNs) h->nowNs = deadline;
            },
            [](void *, const void *) {}};

        A830PowerOps pops{};
        pops.context = this;
        pops.cxPowerOn = [](void *c) -> IOReturn {
            static_cast<ColdHarness *>(c)->calls.push_back("cxPowerOn");
            return kIOReturnSuccess;
        };
        pops.cxPowerOff = [](void *c, uint32_t *w) -> IOReturn {
            auto *h = static_cast<ColdHarness *>(c);
            h->calls.push_back("cxPowerOff");
            *w = h->cxPowerOffWarnings;
            return h->cxPowerOffResult;
        };
        pops.smmuRestore = [](void *c) -> IOReturn {
            static_cast<ColdHarness *>(c)->calls.push_back("smmuRestore");
            return kIOReturnSuccess;
        };
        pops.cxTimerSeed = [](void *c) { static_cast<ColdHarness *>(c)->calls.push_back("cxTimerSeed"); };
        pops.gmuStart = [](void *c, const A830GmuStartArgs *args, uint16_t *) -> IOReturn {
            auto *h = static_cast<ColdHarness *>(c);
            h->calls.push_back("gmuStart");
            h->lastGmuStartCxLost = args->cxLost;
            return kIOReturnSuccess;
        };
        pops.gmuForceOff = [](void *c) -> IOReturn {
            auto *h = static_cast<ColdHarness *>(c);
            h->calls.push_back("gmuForceOff");
            return h->forceOffResult;
        };
        pops.rsccSleep = [](void *) -> IOReturn { return kIOReturnSuccess; };
        pops.oobSet = [](void *) -> IOReturn { return kIOReturnSuccess; };
        pops.oobClear = [](void *) {};
        pops.hfiSend = [](void *, uint8_t, const uint32_t *, uint8_t) -> IOReturn { return kIOReturnSuccess; };
        pops.cpStart = [](void *c, uint32_t, uint16_t *) -> IOReturn {
            static_cast<ColdHarness *>(c)->calls.push_back("cpStart");
            return kIOReturnSuccess;
        };
        pops.secureResume = [](void *c, uint16_t *) -> IOReturn {
            static_cast<ColdHarness *>(c)->calls.push_back("secureResume");
            return kIOReturnSuccess;
        };
        pops.irqEnable = [](void *, uint32_t, bool) {};
        pops.lastSubmitted = [](void *) -> uint32_t { return 10; };
        pops.retired = [](void *c) -> uint32_t { return static_cast<ColdHarness *>(c)->retiredSeqno; };
        pops.prepareCxCollapse = [](void *c) -> IOReturn {
            auto *h = static_cast<ColdHarness *>(c);
            h->calls.push_back("prepareCxCollapse");
            return h->prepareCollapseResult;
        };

        A830RecoveryOps rops{};
        rops.context = this;
        rops.failInflight = [](void *) -> uint32_t { return 1; };
        rops.gate = [](void *c, uint8_t g, uint8_t) {
            static_cast<ColdHarness *>(c)->gates.push_back(g);
        };
        rops.fenceSignal = [](void *) {};
        rops.irqRestore = [](void *) {};
        rops.plan = [](void *, uint8_t, uint32_t *restart) -> uint32_t { *restart = 10; return 1; };
        rops.replay = [](void *, uint32_t *n) -> IOReturn { *n = 0; return kIOReturnSuccess; };
        rops.cxAccessible = [](void *c) -> bool { return static_cast<ColdHarness *>(c)->cxAccessibleVal; };

        pops.gxSupply = [](void *c, bool on) -> IOReturn {
            static_cast<ColdHarness *>(c)->calls.push_back(on ? "gx:on" : "gx:off");
            return kIOReturnSuccess;
        };
        pops.cxLostFound = [](void *c) -> bool {
            auto *h = static_cast<ColdHarness *>(c);
            h->calls.push_back("cxLostFound");
            return h->cxLostFoundVal;
        };

        A830PowerConfig pcfg{};
        pcfg.drainUs = drainUs;
        pcfg.slumber = slumber;
        A830RecoveryConfig rcfg{};
        CHECK(power.init(pcfg, io, env, pops) == kIOReturnSuccess);
        CHECK(rec.init(rcfg, io, env, pops, rops, &power) == kIOReturnSuccess);
        power.start(2, 2);
    }

    unsigned count(const std::string &name) const
    {
        unsigned n = 0;
        for (const auto &c : calls) if (c == name) ++n;
        return n;
    }
};

void testColdRestartFlow()
{
    ColdHarness h;

    /* 1. gmuForceOff fails -> single cold CX collapse -> cxPowerOn/smmuRestore/cxTimerSeed/gmuStart(cxLost=true). */
    h.setup();
    h.forceOffResult = kIOReturnTimeout;
    CHECK(h.rec.recover(A830FaultGmuWatchdog, 0) == kIOReturnSuccess);
    CHECK(!h.rec.lost() && h.power.cxOn() && h.lastGmuStartCxLost);
    CHECK(h.count("gmuForceOff") == 1);
    CHECK(h.count("prepareCxCollapse") == 1 && h.count("cxPowerOff") == 1);
    CHECK(h.count("cxPowerOn") == 1 && h.count("smmuRestore") == 1 && h.count("cxTimerSeed") == 1);

    /* 2. !cxAccessible(): skips capture GMU MMIO reads & gmuForceOff, does single cold CX collapse -> succeeds. */
    h.setup();
    h.cxAccessibleVal = false;
    CHECK(h.rec.recover(A830FaultGmu, 0) == kIOReturnSuccess);
    CHECK(!h.rec.lost() && h.power.cxOn() && h.lastGmuStartCxLost);
    CHECK(h.gmuReads == 0 && h.count("gmuForceOff") == 0);
    CHECK(h.count("prepareCxCollapse") == 1 && h.count("cxPowerOff") == 1 && h.count("cxPowerOn") == 1);

    /* 3. CX still on (Sm8750GpuOffCxStillOn): aborts cleanly without cxPowerOn or retry -> final loss. */
    h.setup();
    h.forceOffResult = kIOReturnTimeout;
    h.cxPowerOffWarnings = Sm8750GpuOffCxStillOn;
    CHECK(h.rec.recover(A830FaultGmu, 0) == kIOReturnNotReady);
    CHECK(h.rec.lost());
    CHECK(h.count("prepareCxCollapse") == 1 && h.count("cxPowerOff") == 1 && h.count("cxPowerOn") == 0);

    /* 4. Register/table access held across beginRecovery drain -> refuse reset and declare lost. */
    h.setup(20);
    CHECK(h.power.accessBegin(false));
    CHECK(h.power.registerAccessInProgress());
    CHECK(h.rec.recover(A830FaultHang, 0) == kIOReturnTimeout);
    h.power.accessEnd(false);
    CHECK(h.rec.lost());
    CHECK(h.count("prepareCxCollapse") == 0 && h.count("cxPowerOff") == 0 && h.count("cpStart") == 0);

    std::puts("PASS: single cold CX collapse recovery, !cxAccessible path, StillOn abort, register-access drain guard");
}

/* The entry's verdict on CX (POWER_DOWN_COMPLETE) is taken before a system sleep that may collapse the whole CX rail: the wake asks
 * the hardware again (A830PowerOps::cxLostFound) and rebuilds cold when it shows the loss, never the other way round. */
void testColdFoundWake()
{
    ColdHarness h;
    auto enter = [&h](uint32_t warnings) {
        h.cxPowerOffWarnings = warnings;
        for (uint32_t tcs = 0; tcs < A8XX_RSCC_TCS_COUNT; ++tcs)
            h.regs[A830_RSCC_REG_BYTE(A8XX_RSCC_TCS_DRV0_STATUS(tcs)) & 0x3ffffu] = A8XX_RSCC_TCS_IDLE;
        CHECK(h.power.enterSlumber(A830SlumberFull) == kIOReturnSuccess);
        CHECK(h.power.phase() == A830PowerSlumber && !h.power.cxOn());
        /* The APPS gfx/gmxc votes go after the CX GDSC is collapsed, never before. */
        CHECK(h.calls.size() >= 2 && h.calls[h.calls.size() - 2] == "cxPowerOff" && h.calls.back() == "gx:off");
        h.calls.clear();
    };

    /* 1. Another voter kept the CX GDSC at the entry; the wake finds CX lost: SMMU, CX timer and GMU firmware rebuilt. */
    h.setup(1000, A830SlumberFull);
    h.retiredSeqno = 10;
    enter(Sm8750GpuOffCxStillOn);
    CHECK(!h.power.cxLost());
    h.cxLostFoundVal = true;
    CHECK(h.power.wake(A830WakeExplicit) == kIOReturnSuccess);
    /* gfx/gmxc voted (and completed) before the CX power-up clears SW_COLLAPSE; taken back once the GMU's RSC holds its own. */
    CHECK(h.calls == (std::vector<std::string>{"gx:on", "cxPowerOn", "cxLostFound", "smmuRestore", "cxTimerSeed", "gmuStart",
                                               "gx:off", "cpStart", "secureResume"}));
    CHECK(h.lastGmuStartCxLost && h.power.stats().coldFound == 1 && !h.power.cxLost());

    /* 2. The same entry with CX found kept: the warm wake as before. */
    enter(Sm8750GpuOffCxStillOn);
    h.cxLostFoundVal = false;
    CHECK(h.power.wake(A830WakeExplicit) == kIOReturnSuccess);
    CHECK(h.calls == (std::vector<std::string>{"gx:on", "cxPowerOn", "cxLostFound", "gmuStart", "gx:off", "cpStart",
                                               "secureResume"}));
    CHECK(!h.lastGmuStartCxLost && h.power.stats().coldFound == 1);

    /* 3. The entry saw CX collapse: cold whatever the reading says (a reading never turns a cold wake warm). */
    enter(0);
    CHECK(h.power.cxLost());
    h.cxLostFoundVal = false;
    CHECK(h.power.wake(A830WakeExplicit) == kIOReturnSuccess);
    CHECK(h.count("smmuRestore") == 1 && h.lastGmuStartCxLost && h.power.stats().coldFound == 1);

    std::puts("PASS: a wake rebuilds cold when the hardware shows CX lost after an entry that saw it kept, never the reverse");
}

/* Sm8750GpuPowerReadKept: what the power-off leaves alone reads the same after it, and a GPU_CC that lost power reads otherwise. */
void testSm8750PowerKeptWords()
{
    struct RegCtx {
        std::map<std::pair<uint32_t, uint32_t>, uint32_t> regs;
    } ctx;
    Sm8750GpuPowerIo io{};
    io.cookie = &ctx;
    io.read32 = [](void *c, unsigned b, uint32_t off, uint32_t *val) -> int {
        auto &m = static_cast<RegCtx *>(c)->regs;
        auto it = m.find({uint32_t(b), off});
        *val = it == m.end() ? 0u : it->second;
        return 0;
    };
    io.write32 = [](void *c, unsigned b, uint32_t off, uint32_t val) -> int {
        static_cast<RegCtx *>(c)->regs[{uint32_t(b), off}] = val;
        return 0;
    };
    io.delay_us = [](void *, unsigned) -> int { return 0; };
    const auto cc = [&ctx](uint32_t off) -> uint32_t & { return ctx.regs[{uint32_t(Sm8750GpuGpuCc), off}]; };

    /* GPU_CC as Sm8750GpuPowerOn leaves it (gpucc-sm8750.c gpu_cc_pll0_config, both RCGs' rate, the CX GDSC on); the
     * power-off parks the RCGs on XO, so their CFG is not a kept word. */
    cc(0x0) = 0x80000005u; cc(0x4) = 1; cc(0x10) = 0x00440034u; cc(0x14) = 0x1555; cc(0x18) = 0x407;
    cc(0x1c) = 2; cc(0x20) = 0x19660387u; cc(0x24) = 0x098060a0u; cc(0x28) = 0xb416cb20u;
    cc(0x931c) = 0x201; cc(0x93f0) = 0x505; cc(0x9080) = 0x80228800u; cc(0x9084) = kGdscPowerDownComplete;
    uint32_t up[Sm8750GpuKeptWords], down[Sm8750GpuKeptWords], lost[Sm8750GpuKeptWords];
    CHECK(Sm8750GpuPowerReadKept(&io, up) == Sm8750GpuPowerOk);
    CHECK(up[0] == 0x00440034u && up[6] == 0x228800u);

    Sm8750GpuPowerTrace trace{};
    CHECK(Sm8750GpuPowerOff(&io, &trace) == Sm8750GpuPowerOk);
    CHECK((cc(0x9080) & 1) && cc(0x4) == 0);            /* the collapse request and PLL0 in standby changed nothing kept */
    CHECK(Sm8750GpuPowerReadKept(&io, down) == Sm8750GpuPowerOk);
    CHECK(std::memcmp(up, down, sizeof up) == 0);

    /* GPU_CC back at its power-on state: every configuration word reads otherwise. */
    for (uint32_t off : Sm8750GpuKeptOffsets) cc(off) = 0;
    CHECK(Sm8750GpuPowerReadKept(&io, lost) == Sm8750GpuPowerOk);
    for (unsigned i = 0; i < Sm8750GpuKeptWords; ++i) CHECK(lost[i] != up[i]);

    std::puts("PASS: Sm8750GpuPowerReadKept: the power-off keeps the 9 words, a GPU_CC that lost power reads otherwise");
}

/* The wake line compares a failed wake with the last one that powered up, also across several failed ones. */
void testCxWakeCarry()
{
    A830CxWakeReading good{}, failed{}, next{};
    good.compared = 9;
    good.gdscOff[2] = 0x2a00010au;
    good.gdscFound[0] = 0x7222f801u;
    good.rsccFound = 0x10006u;
    good.tcmRet = 1;
    good.clocksPre = A830CxClocks{0x02, 0x3f, 0, 1, 1, 1, 1, true};
    A830CxWakeCarry(good, &failed);
    CHECK(failed.clocksPrevPre.valid && failed.clocksPrevPre.aonEn == 0x3f && !failed.clocksPre.valid);
    CHECK(failed.prevValid && failed.gdscPrevOff[2] == 0x2a00010au && failed.gdscPrevFound[0] == 0x7222f801u &&
          failed.rsccPrevFound == 0x10006u && failed.tcmRet == UINT32_MAX && !failed.compared);
    failed.compared = 9;
    failed.powerStatus = Sm8750GpuPowerTimeout;
    failed.gdscFound[0] = 0x02228801u;
    A830CxWakeCarry(failed, &next);
    CHECK(next.prevValid && next.gdscPrevFound[0] == 0x7222f801u && next.rsccPrevFound == 0x10006u &&
          next.clocksPrevPre.aonOff == 0x02 && next.clocksPrevPre.gpll0Lock == 1);
    A830CxWakeCarry(A830CxWakeReading{}, &next);
    CHECK(!next.prevValid);
    std::puts("PASS: a failed wake's line compares with the last wake that powered up");
}

} // namespace

int main()
{
    testSm8750PowerOffRejectsAllOnes();
    testGmuCollapseGxForCxOff();
    testColdRestartFlow();
    testColdFoundWake();
    testSm8750PowerKeptWords();
    testCxWakeCarry();
    return 0;
}
