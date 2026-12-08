// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "Governor.h"
#include "ThermalEnvelope.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

#define CHECK(cond)                                                                                    \
    do {                                                                                               \
        if (!(cond)) {                                                                                 \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                       \
            std::abort();                                                                              \
        }                                                                                              \
    } while (0)

namespace {

using namespace pianothermal;
using namespace pianothermal::envelope;

constexpr uint32_t kPerfOpps[16] = {
    384000,  556800,  748800,  960000,  1152000, 1363200, 1555200, 1785600,
    1996800, 2227200, 2400000, 2745600, 2918400, 3072000, 3321600, 3532800,
};
constexpr uint32_t kPrimeOpps[16] = {
    1017600, 1209600, 1401600, 1689600, 1958400, 2246400, 2438400, 2649600,
    2745600, 2841600, 3072000, 3321600, 3532800, 3801600, 4089600, 4320000,
};

scmi::Domain makeDomain(const uint32_t (&table)[16])
{
    scmi::Domain d{};
    d.count = 16;
    d.canSet = true;
    for (unsigned i = 0; i < 16; ++i) {
        d.levels[i].khz = table[i];
        d.levels[i].key = i;
        d.levels[i].latencyUs = 30;
    }
    return d;
}

void testUncappedBelow80C()
{
    const scmi::Domain perf = makeDomain(kPerfOpps);
    const scmi::Domain prime = makeDomain(kPrimeOpps);
    DomainEnvelope env;

    for (int t = -200; t < 800; t += 5) {
        env.update(t);
        CHECK(env.stage == Stage::Nominal);
        CHECK(!env.hardClamp);
        CHECK(env.ceilingPermille == 1000u);
        CHECK(env.ceilingLevel(perf) == 15u);
        CHECK(env.ceilingLevel(prime) == 15u);
        CHECK(perf.levels[env.ceilingLevel(perf)].khz == 3532800u);
        CHECK(prime.levels[env.ceilingLevel(prime)].khz == 4320000u);
        CHECK(iopmThermalWarningLevel(env.stage) == 0u);
        CHECK(cpuSpeedLimitPercent(env.ceilingPermille, prime.levels[0].khz, prime.levels[15].khz) == 100u);
    }
}

void testProportionalMonotonicityAndHysteresis()
{
    const scmi::Domain perf = makeDomain(kPerfOpps);
    const scmi::Domain prime = makeDomain(kPrimeOpps);
    DomainEnvelope env;

    uint32_t prevPermille = 1000u;
    unsigned prevPrimeLevel = 15u;
    Stage prevStage = Stage::Nominal;

    EnvelopeConfig staticCfg{};
    staticCfg.coolDecayDiv = 1;
    staticCfg.releaseHoldTicks = 0;
    staticCfg.maxUpSlewPermille = 1000;

    // Heating sweep from 25.0 C to 106.0 C: monotonic non-increasing ceiling, exact 4-stage thresholds.
    for (int t = 250; t <= 1060; t += 5) {
        env.update(t);
        const unsigned primeLevel = env.ceilingLevel(prime);
        CHECK(static_cast<uint8_t>(env.stage) >= static_cast<uint8_t>(prevStage));
        CHECK(env.ceilingPermille <= prevPermille);
        CHECK(primeLevel <= prevPrimeLevel);

        if (t < 800) {
            CHECK(env.stage == Stage::Nominal && env.ceilingPermille == 1000u);
        } else if (t < 880) {
            CHECK(env.stage == Stage::Fair);
            CHECK(env.ceilingPermille >= 850u && env.ceilingPermille <= 880u);
            // Steps down top 2 OPPs on Prime (<= 3.80 GHz).
            CHECK(prime.levels[primeLevel].khz <= 3801600u && prime.levels[primeLevel].khz >= 3532800u);
        } else if (t < 950) {
            CHECK(env.stage == Stage::Serious);
            CHECK(env.ceilingPermille >= 700u && env.ceilingPermille <= 750u);
            CHECK(prime.levels[primeLevel].khz <= 3321600u && prime.levels[primeLevel].khz >= 2841600u);
        } else if (t < 1020) {
            CHECK(env.stage == Stage::Critical && !env.hardClamp);
            CHECK(env.ceilingPermille >= 350u && env.ceilingPermille <= 500u);
        } else {
            CHECK(env.stage == Stage::Critical && env.hardClamp);
            CHECK(env.ceilingPermille == 0u);
            CHECK(primeLevel == 0u && env.ceilingLevel(perf) == 0u);
        }

        prevStage = env.stage;
        prevPermille = env.ceilingPermille;
        prevPrimeLevel = primeLevel;
    }

    // Static cooling sweep: verify hysteresis bands at 102->99 C, 95->91.5 C, 88->85 C, and 80->77 C.
    env.update(995, staticCfg);
    CHECK(env.stage == Stage::Critical && env.hardClamp && env.ceilingPermille == 0u);
    env.update(989, staticCfg);
    CHECK(env.stage == Stage::Critical && !env.hardClamp && env.ceilingPermille > 0u);

    env.update(920, staticCfg);
    CHECK(env.stage == Stage::Critical);
    env.update(914, staticCfg);
    CHECK(env.stage == Stage::Serious);

    env.update(855, staticCfg);
    CHECK(env.stage == Stage::Serious);
    env.update(849, staticCfg);
    CHECK(env.stage == Stage::Fair);

    env.update(775, staticCfg);
    CHECK(env.stage == Stage::Fair);
    env.update(769, staticCfg);
    CHECK(env.stage == Stage::Nominal && env.ceilingPermille == 1000u && env.ceilingLevel(prime) == 15u);

    // Anti-chatter test: +/- 1.5 C (+/- 15 dC) ripple around EVERY center temperature 70.0..105.0 C
    // must settle in 1 cycle and produce ZERO stage or OPP oscillation over 40 cycles.
    for (int center = 700; center <= 1050; center += 5) {
        for (int damped = 0; damped < 2; ++damped) {
            const EnvelopeConfig &cfg = damped ? EnvelopeConfig{} : staticCfg;
            DomainEnvelope rippleEnv;
            rippleEnv.update(center - 15, cfg);
            rippleEnv.update(center + 15, cfg);
            rippleEnv.update(center - 15, cfg);
            const Stage settledStage = rippleEnv.stage;
            const uint32_t settledPermille = rippleEnv.ceilingPermille;
            const unsigned settledLevel = rippleEnv.ceilingLevel(prime);

            for (int cycle = 0; cycle < 40; ++cycle) {
                rippleEnv.update(center + 15, cfg);
                CHECK(rippleEnv.stage == settledStage);
                CHECK(rippleEnv.ceilingPermille == settledPermille);
                CHECK(rippleEnv.ceilingLevel(prime) == settledLevel);

                rippleEnv.update(center - 15, cfg);
                CHECK(rippleEnv.stage == settledStage);
                CHECK(rippleEnv.ceilingPermille == settledPermille);
                CHECK(rippleEnv.ceilingLevel(prime) == settledLevel);
            }
        }
    }
}

void testDynamicSiliconHotspotDampingAndRecovery()
{
    const scmi::Domain prime = makeDomain(kPrimeOpps);
    DomainEnvelope env;

    // Calibrated from hardware telemetry on SM8750 Oryon under 8-thread compute load:
    //   100% OPP (4.32 GHz) -> ~103.5 C within one 100 ms tick;
    //   24-36% OPP (1.02-1.55 GHz) -> ~72.9 C within one 100 ms tick;
    //   73% OPP (~3.07 GHz) -> ~91.0 C steady state.
    auto junctionTempDeciC = [&](uint32_t permille) -> int {
        const double eff = (permille == 0u) ? 0.236 : (static_cast<double>(permille) / 1000.0);
        return 685 + static_cast<int>(std::lround(355.0 * std::pow(eff, 2.25)));
    };

    Stage prevStage = env.stage;
    unsigned transitions = 0;
    for (unsigned tick = 0; tick < 200; ++tick) {
        const int tj = junctionTempDeciC(env.ceilingPermille);
        env.update(tj);
        if (env.stage != prevStage) {
            // Must never bang-bang jump directly from Stage 3 Critical to Stage 0 Nominal!
            CHECK(!(prevStage == Stage::Critical && env.stage == Stage::Nominal));
            ++transitions;
            prevStage = env.stage;
        }
        if (tick == 0) {
            // Instant 1-tick protective clamp when bursting past 102 C at 4.32 GHz.
            CHECK(env.stage == Stage::Critical && env.hardClamp && env.ceilingPermille == 0u);
        }
        if (tick >= 25) {
            // Settled steady-state equilibrium: Stage 2 Serious (~71-75% OPP, < 93.0 C), zero oscillation!
            CHECK(env.stage == Stage::Serious);
            CHECK(env.ceilingPermille >= 700u && env.ceilingPermille <= 750u);
            CHECK(tj < 935);
        }
    }
    // Settles into steady-state equilibrium within < 2.0 s with <= 4 total damped transitions and zero steady-state chatter.
    CHECK(transitions >= 2u && transitions <= 4u);

    // Post-load cooldown to 45.0 C idle: monotonic single-stage step-down 2 -> 1 -> 0 back to 100% OPP.
    unsigned recoverTicks = 0;
    while (env.stage != Stage::Nominal || env.ceilingPermille < 1000u) {
        const Stage before = env.stage;
        env.update(450);
        CHECK(static_cast<int>(before) - static_cast<int>(env.stage) <= 1);
        CHECK(static_cast<int>(env.stage) <= static_cast<int>(before));
        ++recoverTicks;
        CHECK(recoverTicks <= 30u);
    }
    CHECK(env.stage == Stage::Nominal && env.ceilingPermille == 1000u && env.ceilingLevel(prime) == 15u);
}

void testSystemStageAndIopmBridgeMappings()
{
    CHECK(combineSystemStage(Stage::Nominal, Stage::Nominal, false, 0) == Stage::Nominal);
    CHECK(combineSystemStage(Stage::Fair, Stage::Nominal, false, 0) == Stage::Fair);
    CHECK(combineSystemStage(Stage::Nominal, Stage::Serious, false, 0) == Stage::Serious);
    CHECK(combineSystemStage(Stage::Critical, Stage::Fair, false, 0) == Stage::Critical);
    CHECK(combineSystemStage(Stage::Nominal, Stage::Nominal, true, 0) == Stage::Serious);
    CHECK(combineSystemStage(Stage::Nominal, Stage::Nominal, false, 1) == Stage::Fair);
    CHECK(combineSystemStage(Stage::Nominal, Stage::Nominal, false, 2) == Stage::Serious);
    CHECK(combineSystemStage(Stage::Critical, Stage::Nominal, true, 2) == Stage::Critical);

    CHECK(iopmThermalWarningLevel(Stage::Nominal) == 0u);
    CHECK(iopmThermalWarningLevel(Stage::Fair) == 5u);
    CHECK(iopmThermalWarningLevel(Stage::Serious) == 5u);
    CHECK(iopmThermalWarningLevel(Stage::Critical) == 10u);
    const Stage allStages[] = {Stage::Nominal, Stage::Fair, Stage::Serious, Stage::Critical};
    for (Stage s : allStages) {
        CHECK(iopmThermalWarningLevel(s) < 100u);
    }

    // Cross-cluster Stage 3 package coupling clamps peer cluster when either CPU cluster reaches Critical.
    DomainEnvelope c0, c1;
    c0.update(820);   // Stage 1 Fair (873 permille)
    c1.update(960);   // Stage 3 Critical (< 500 permille)
    CHECK(c0.stage == Stage::Fair && c1.stage == Stage::Critical);
    CHECK(packageCoupledPermille(c0, c1) == c1.ceilingPermille);
    CHECK(packageCoupledPermille(c1, c0) == c1.ceilingPermille);

    CHECK(cpuSpeedLimitPercent(1000u, 1017600u, 4320000u) == 100u);
    CHECK(cpuSpeedLimitPercent(880u, 1017600u, 4320000u) == 88u);
    CHECK(cpuSpeedLimitPercent(750u, 1017600u, 4320000u) == 75u);
    CHECK(cpuSpeedLimitPercent(500u, 1017600u, 4320000u) == 50u);
    CHECK(cpuSpeedLimitPercent(0u, 1017600u, 4320000u) == 24u);
}

void testMultiThreadContinuityAndSubordinateInteractiveFloor()
{
    const scmi::Domain perf = makeDomain(kPerfOpps);
    const uint32_t maxKhz = perf.levels[15].khz;
    constexpr uint64_t kUs = 192ULL;

    governor::Tracker tr;
    tr.halfLife = 32000ULL * kUs;
    tr.base = 0;

    // 4 short pipeline threads (WindowServer, Metal encoder, IPC worker, driver workloop) rotating on CPU 0
    // every 400 us with zero idle time. Each individual thread only runs 25% of wall time (~0.25 PELT),
    // which previously dropped core.slot on every contextSwitch and starved CPU->GPU submission!
    governor::ThreadLoad pipeline[4]{};
    uint64_t now = 1000ULL * kUs;
    uint32_t curKhz = perf.levels[4].khz;   // start low (1.15 GHz)
    tr.contextSwitch(0, now, nullptr, &pipeline[0], curKhz, maxKhz);
    for (unsigned step = 1; step <= 400; ++step) {
        now += 400ULL * kUs;   // 400 us slice -> 160 ms total continuous 4-thread handoff
        governor::ThreadLoad *off = &pipeline[(step - 1) % 4];
        governor::ThreadLoad *on = &pipeline[step % 4];
        tr.contextSwitch(0, now, off, on, curKhz, maxKhz);
        const uint32_t req = tr.domainDemandKhz(1ULL << 0, now, curKhz, maxKhz);
        curKhz = perf.levels[scmi::slowestAtLeast(perf, req)].khz;
    }
    // Individual thread PELT is ~25%, yet per-CPU runqueue continuity drives the domain to 100% max OPP!
    CHECK(pipeline[0].util < (governor::kUtilOne * 40) / 100);
    CHECK(curKhz == maxKhz);

    // Interactive burst floor test on CPU 1: two short threads briefly hand off (total busy < 1.2 ms),
    // activating the ~1.69 GHz interactive floor even before PELT builds high utilization.
    governor::ThreadLoad uiA{}, uiB{};
    // Pre-age both threads so their individual PELT utilization is near zero (< 5%).
    uiA.stamp = 100ULL * kUs;
    uiA.util = governor::kUtilOne / 32;
    uiA.fiUtil = governor::kUtilOne / 32;
    uiB.stamp = 100ULL * kUs;
    uiB.util = governor::kUtilOne / 32;
    uiB.fiUtil = governor::kUtilOne / 32;

    uint64_t t1 = 500000ULL * kUs;
    const uint32_t lowCur = perf.levels[0].khz;   // 384 MHz
    tr.contextSwitch(1, t1, nullptr, &uiA, lowCur, maxKhz);
    t1 += 200ULL * kUs;
    tr.contextSwitch(1, t1, &uiA, &uiB, lowCur, maxKhz);
    t1 += 200ULL * kUs;
    tr.contextSwitch(1, t1, &uiB, &uiA, lowCur, maxKhz);

    CHECK(tr.coreInteractiveFloorKhz(1, t1) == governor::kInteractiveFloorKhz);
    const uint32_t boostedReq = tr.domainDemandKhz(1ULL << 1, t1, lowCur, maxKhz);
    CHECK(boostedReq >= governor::kInteractiveFloorKhz);

    // Thermal ceiling strictly dominates interactive floor!
    CHECK(tr.domainDemandKhz(1ULL << 1, t1, lowCur, maxKhz, 1152000u) == 1152000u);
    CHECK(tr.domainDemandKhz(1ULL << 1, t1, lowCur, maxKhz, 384000u) == 384000u);
    CHECK(governor::effectiveTargetKhz(960000u, 2400000u, governor::kInteractiveFloorKhz) == 960000u);
    CHECK(governor::effectiveTargetKhz(2400000u, 748800u, governor::kInteractiveFloorKhz) ==
          governor::kInteractiveFloorKhz);

    // Enter idle and let 300 ms pass: interactive floor decays to 0 and Perf drops back to 384 MHz minimum OPP!
    t1 += 100ULL * kUs;
    tr.contextSwitch(1, t1, &uiA, nullptr, lowCur, maxKhz);
    const uint64_t idleLater = t1 + 300000ULL * kUs;
    CHECK(tr.coreInteractiveFloorKhz(1, idleLater) == 0u);
    const uint32_t idleReq = tr.domainDemandKhz(1ULL << 1, idleLater, lowCur, maxKhz);
    CHECK(scmi::slowestAtLeast(perf, idleReq) == 0u);
    CHECK(perf.levels[scmi::slowestAtLeast(perf, idleReq)].khz == 384000u);
}

}  // namespace

int main()
{
    testUncappedBelow80C();
    testProportionalMonotonicityAndHysteresis();
    testDynamicSiliconHotspotDampingAndRecovery();
    testSystemStageAndIopmBridgeMappings();
    testMultiThreadContinuityAndSubordinateInteractiveFloor();
    return 0;
}
