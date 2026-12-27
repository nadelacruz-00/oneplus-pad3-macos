// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ERHAI_THERMAL_SERVICE_CLASS "Sm8750Thermal"
#define ERHAI_THERMAL_STATE_PROP "thermal-state"
#define ERHAI_THERMAL_NOTIFY_NAME "com.apple.system.thermalpressurelevel"
#define ERHAI_POLICY_LPM_SYSCTL "machdep.sm8750_policy_lpm"

// OSThermalPressureLevel (<libkern/OSThermalNotification.h>). Foundation's _NSProcessInfoNotifyThermalState maps
// 1 Moderate and 2 Heavy to Fair, 3 Trapping to Serious, 4 Sleeping to Critical; powerd counts 2 and up as a bad
// system load. Neither starts ThermalTrap, which follows Thermal_Level_Warning.
enum {
    ERHAI_OSX_THERMAL_PRESSURE_NOMINAL = 0,
    ERHAI_OSX_THERMAL_PRESSURE_MODERATE = 1,
    ERHAI_OSX_THERMAL_PRESSURE_HEAVY = 2,
    ERHAI_OSX_THERMAL_PRESSURE_TRAPPING = 3,
    // libkern/OSThermalNotification.h: kOSThermalPressureLevelSleeping (4).
    ERHAI_OSX_THERMAL_PRESSURE_SLEEPING = 4,
};

// Sm8750Thermal's thermal-state; a missing or negative state is unknown, which no pressure level expresses.
#define ERHAI_THERMAL_PRESSURE_UNKNOWN UINT64_MAX

static inline uint64_t erhai_thermal_pressure_from_state(int64_t state)
{
    if (state < 0)
        return ERHAI_THERMAL_PRESSURE_UNKNOWN;
    if (state == 0)
        return ERHAI_OSX_THERMAL_PRESSURE_NOMINAL;
    if (state == 1)
        return ERHAI_OSX_THERMAL_PRESSURE_MODERATE;
    if (state == 2)
        return ERHAI_OSX_THERMAL_PRESSURE_TRAPPING;
    return ERHAI_OSX_THERMAL_PRESSURE_SLEEPING;
}

// An unknown state is not posted: the last level stays until the service reports again.
static inline int erhai_thermal_pressure_should_post(uint64_t last, uint64_t next)
{
    return next != ERHAI_THERMAL_PRESSURE_UNKNOWN && next != last;
}

#ifdef __cplusplus
}
#endif
