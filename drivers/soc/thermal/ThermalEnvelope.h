// SPDX-License-Identifier: BSD-2-Clause-Patent
// Thermal zones and cooling devices as Linux runs them (linux-sm8750 e87020348141, erhai-v1.0.2): trip lists
// (thermal_core.c thermal_zone_handle_trips), passive polling (monitor_thermal_zone), step_wise (gov_step_wise.c),
// deepest instance wins (thermal_helpers.c __thermal_cdev_update). Cooling state n is n levels below the fastest.
#pragma once

#include <stdint.h>
#include "ErhaiThermalBoard.h"
#include "Scmi.h"

namespace sm8750thermal::envelope {

// NSProcessInfoThermalState order. Fair: a cooling device is below its fastest level. Serious: a hot trip is reached,
// or a device is at its slowest level with a passive trip still reached. Critical: a critical trip, halting.
enum class Stage : uint8_t { Nominal = 0, Fair = 1, Serious = 2, Critical = 3 };

enum Cdev : uint8_t { kCpu0, kCpu1, kGpu, kCdevs };

// Outside the signed 12-bit TSENS range; a missing sample is not a temperature.
constexpr int kNoTemperature = -2049;
struct TemperatureReadings {
    int domain[kCdevs] = {kNoTemperature, kNoTemperature, kNoTemperature};

    int cpuPeak() const
    {
        if (domain[kCpu0] == kNoTemperature || domain[kCpu1] == kNoTemperature) return kNoTemperature;
        return domain[kCpu0] > domain[kCpu1] ? domain[kCpu0] : domain[kCpu1];
    }

    template <typename Sink> static void publish(Sink &sink, const char *key, int value)
    {
        if (value == kNoTemperature) sink.removeProperty(key);
        else sink.setProperty(key, uint64_t(uint32_t(value)), 32);
    }

    template <typename Sink> void publishDomains(Sink &sink) const
    {
        publish(sink, "cpu0-temp-deci-c", domain[kCpu0]);
        publish(sink, "cpu1-temp-deci-c", domain[kCpu1]);
        publish(sink, "gpu-temp-deci-c", domain[kGpu]);
    }
};
constexpr int kNoTarget = -1;   // THERMAL_NO_TARGET
enum class Trend : uint8_t { stable, raising, dropping };

struct TripState {
    bool reached = false;
    int threshold(const erhai::Trip &t) const { return reached ? t.milliC - t.hystMilliC : t.milliC; }
    bool crosses(const erhai::Trip &t, int milliC) const { return reached ? milliC < threshold(t) : milliC >= t.milliC; }
};

// struct thermal_instance; THERMAL_NO_LIMIT bounds are 0 and the device's maximum state.
struct Instance {
    uint8_t cdev = kCdevs;
    uint8_t lower = 0;
    int target = kNoTarget;
    bool initialized = false;
};

constexpr int clampState(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

// gov_step_wise.c get_target_state.
inline int stepWiseTarget(const Instance &in, unsigned cur, unsigned maxState, Trend trend, bool throttle)
{
    const int upper = int(maxState), lower = in.lower < maxState ? int(in.lower) : upper;
    if (!in.initialized) return throttle ? clampState(int(cur) + 1, lower, upper) : kNoTarget;
    if (throttle) {
        if (trend == Trend::raising) return clampState(int(cur) + 1, lower, upper);
        if (trend == Trend::dropping) return clampState(int(cur) - 1, lower + 1 < upper ? lower + 1 : upper, upper);
    } else if (trend == Trend::dropping) {
        return kNoTarget;
    }
    return in.target;
}

struct Zone {
    static constexpr unsigned kMaxPassive = 2, kMaxInstances = 3;
    erhai::Trip passive[kMaxPassive]{};
    Instance instances[kMaxPassive][kMaxInstances]{};
    unsigned passiveCount = 0;
    erhai::Trip hot{};
    bool hasHot = false;
    uint32_t pollMs = 0;   // polling-delay-passive

    TripState passiveState[kMaxPassive]{}, hotState{};
    bool seen = false;
    int temperature = 0, lastTemperature = 0;
    uint64_t nextPollMs = 0;

    bool anyPassiveReached() const
    {
        for (unsigned i = 0; i < passiveCount; ++i)
            if (passiveState[i].reached) return true;
        return false;
    }
    bool crossing(int milliC) const
    {
        for (unsigned i = 0; i < passiveCount; ++i)
            if (passiveState[i].crosses(passive[i], milliC)) return true;
        return hasHot && hotState.crosses(hot, milliC);
    }
};

struct CoolingDevice {
    unsigned maxState = 0, state = 0;
};

class Zones {
public:
    static constexpr unsigned kTsensSensors = 16;
    Zone tsens[4][kTsensSensors]{};
    Zone xo{};
    CoolingDevice cdev[kCdevs]{};

    Zones()
    {
        for (unsigned c = 0; c < 4; ++c) {
            for (unsigned s = 0; s < erhai::tsens[c].count && s < kTsensSensors; ++s) {
                Zone &z = tsens[c][s];
                const bool passive = s >= 1 && s <= erhai::tsens[c].passiveLast;
                if (passive && c < 2) {
                    bindPassive(z, erhai::cpuPassive, c == 0 ? kCpu0 : kCpu1);
                    z.pollMs = erhai::cpuPollMs;
                } else if (passive && c == 2) {
                    bindPassive(z, erhai::gpuPassive, kGpu);
                    z.pollMs = erhai::gpuPollMs;
                }
                // gpuss0-7 have no hot trip.
                if (!(passive && c == 2)) {
                    z.hot = erhai::tsensHot;
                    z.hasHot = true;
                }
            }
        }
        bindPassive(xo, erhai::xoPassive0, kCpu0, kCpu1, kGpu);
        xo.instances[0][2].lower = erhai::xoGpuLowerState;
        bindPassive(xo, erhai::xoPassive1, kCpu0, kCpu1);
        xo.hot = erhai::xoHot;
        xo.hasHot = true;
        xo.pollMs = erhai::xoPollMs;
    }

    // Evaluates the zone on a trip crossing (the threshold interrupt) or when its passive poll is due. A sensor without
    // a reading is not sampled and keeps its state, as thermal_zone_recheck does.
    bool sample(Zone &zone, int milliC, uint64_t nowMs)
    {
        const bool polled = zone.anyPassiveReached() && nowMs >= zone.nextPollMs;
        if (zone.seen && !polled && !zone.crossing(milliC)) return false;
        zone.lastTemperature = zone.seen ? zone.temperature : INT32_MIN;   // THERMAL_TEMP_INIT
        zone.temperature = milliC;
        zone.seen = true;
        for (unsigned i = 0; i < zone.passiveCount; ++i) cross(zone.passiveState[i], zone.passive[i], milliC);
        if (zone.hasHot) cross(zone.hotState, zone.hot, milliC);
        const Trend trend = milliC > zone.lastTemperature ? Trend::raising
                          : milliC < zone.lastTemperature ? Trend::dropping : Trend::stable;
        for (unsigned i = 0; i < zone.passiveCount; ++i) {
            const bool throttle = milliC >= zone.passiveState[i].threshold(zone.passive[i]);
            for (Instance &in : zone.instances[i]) {
                if (in.cdev >= kCdevs) continue;
                const CoolingDevice &d = cdev[in.cdev];
                in.target = stepWiseTarget(in, d.state, d.maxState, trend, throttle);
                in.initialized = true;
            }
        }
        for (unsigned d = 0; d < kCdevs; ++d) update(d);
        if (zone.anyPassiveReached())
            zone.nextPollMs = polled && zone.nextPollMs + zone.pollMs > nowMs ? zone.nextPollMs + zone.pollMs
                                                                              : nowMs + zone.pollMs;
        return true;
    }

    void setMaxState(unsigned d, unsigned maxState)
    {
        if (cdev[d].maxState == maxState) return;
        cdev[d].maxState = maxState;
        update(d);
    }

    Stage stage() const
    {
        bool limited = false;
        for (unsigned d = 0; d < kCdevs; ++d) {
            if (!cdev[d].state) continue;
            limited = true;
            if (cdev[d].state >= cdev[d].maxState && passiveReached(d)) return Stage::Serious;
        }
        for (const auto &controller : tsens)
            for (const Zone &z : controller)
                if (z.hotState.reached) return Stage::Serious;
        if (xo.hotState.reached) return Stage::Serious;
        return limited ? Stage::Fair : Stage::Nominal;
    }

private:
    static void bindPassive(Zone &z, const erhai::Trip &trip, Cdev a, Cdev b = kCdevs, Cdev c = kCdevs)
    {
        const unsigned i = z.passiveCount++;
        z.passive[i] = trip;
        z.instances[i][0].cdev = a;
        z.instances[i][1].cdev = b;
        z.instances[i][2].cdev = c;
    }

    static void cross(TripState &st, const erhai::Trip &t, int milliC)
    {
        if (st.crosses(t, milliC)) st.reached = !st.reached;
    }

    template <typename F> void forEachZone(F f) const
    {
        for (const auto &controller : tsens)
            for (const Zone &z : controller) f(z);
        f(xo);
    }

    void update(unsigned d)
    {
        int target = 0;
        forEachZone([&](const Zone &z) {
            for (unsigned i = 0; i < z.passiveCount; ++i)
                for (const Instance &in : z.instances[i])
                    if (in.cdev == d && in.target > target) target = in.target;
        });
        cdev[d].state = unsigned(target) > cdev[d].maxState ? cdev[d].maxState : unsigned(target);
    }

    bool passiveReached(unsigned d) const
    {
        bool reached = false;
        forEachZone([&](const Zone &z) {
            for (unsigned i = 0; i < z.passiveCount; ++i)
                for (const Instance &in : z.instances[i])
                    if (in.cdev == d && z.passiveState[i].reached) reached = true;
        });
        return reached;
    }
};

inline unsigned cpuCeilingLevel(const scmi::Domain &dom, unsigned state)
{
    if (!dom.count) return 0;
    return state >= dom.count ? 0 : dom.count - 1 - state;
}

// levels: the GPU driver's levels for the fused bin, lowest first (erhai_gpu_levels_khz). 0 clears the thermal slot.
inline uint32_t gpuCeilingKhz(const uint32_t *levels, unsigned n, unsigned state)
{
    if (!state || !n) return 0;
    return levels[state >= n ? 0 : n - 1 - state];
}

struct GpuVote {
    unsigned acceptedKhz = 0;  // Last accepted thermal slot request, before OPP rounding.

    template <typename Vote, typename ParkIfAbove>
    void update(unsigned cap, unsigned required, Vote vote, ParkIfAbove parkIfAbove)
    {
        if (cap == acceptedKhz) return;
        if (vote(cap)) acceptedKhz = cap;
        else if (required) parkIfAbove(required);
        // Leave failed votes pending on the existing poll. A pre-registration
        // park can be a no-op; a live DCVS park lasts for the boot.
    }
};

// Thermal_Level_Warning. Only Warning (100) and Trap (110) act: IOPMrootDomain sets thermalWarningState, powerd creates
// /private/var/run/thermal/.thermalpressure, ThermalTrap shows its warning and sleeps the system or traps the screen.
// Linux takes no action before the critical trip, which halts here, so neither is sent.
constexpr uint32_t iopmThermalWarningLevel(Stage s)
{
    switch (s) {
    case Stage::Nominal:
        return 0u;
    case Stage::Fair:
    case Stage::Serious:
        return 5u;
    case Stage::Critical:
        return 10u;
    }
    return 0u;
}

// kIOPMCPUPowerLimitProcessorSpeedKey, percent of the fastest level.
constexpr uint32_t cpuSpeedLimitPercent(uint32_t ceilingKhz, uint32_t maxKhz)
{
    if (!maxKhz || ceilingKhz >= maxKhz) return 100u;
    const uint32_t pct = uint32_t((uint64_t(ceilingKhz) * 100u + maxKhz / 2u) / maxKhz);
    return pct ? pct : 1u;
}

}  // namespace sm8750thermal::envelope
