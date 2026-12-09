// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ERHAI_THERMAL_SERVICE_CLASS "Sm8750Thermal"
#define ERHAI_THERMAL_STATE_PROP "thermal-state"
#define ERHAI_THERMAL_NOTIFY_NAME "com.apple.system.thermalpressurelevel"

// macOS TARGET_OS_OSX OSThermalPressureLevel values (<libkern/OSThermalNotification.h>),
// consumed by powerd and Foundation NSProcessInfo.processInfo.thermalState:
//   0 Nominal  -> NSProcessInfoThermalStateNominal  (0)
//   1 Moderate -> NSProcessInfoThermalStateFair     (1)
//   3 Trapping -> NSProcessInfoThermalStateSerious  (2)
//   4 Sleeping -> NSProcessInfoThermalStateCritical (3)
enum {
    ERHAI_OSX_THERMAL_PRESSURE_NOMINAL = 0,
    ERHAI_OSX_THERMAL_PRESSURE_MODERATE = 1,
    ERHAI_OSX_THERMAL_PRESSURE_HEAVY = 2,
    ERHAI_OSX_THERMAL_PRESSURE_TRAPPING = 3,
    // libkern/OSThermalNotification.h: kOSThermalPressureLevelSleeping (4).
    ERHAI_OSX_THERMAL_PRESSURE_SLEEPING = 4,
};

static inline uint64_t erhai_thermal_pressure_from_state(int64_t state)
{
    if (state <= 0)
        return ERHAI_OSX_THERMAL_PRESSURE_NOMINAL;
    if (state == 1)
        return ERHAI_OSX_THERMAL_PRESSURE_MODERATE;
    if (state == 2)
        return ERHAI_OSX_THERMAL_PRESSURE_TRAPPING;
    return ERHAI_OSX_THERMAL_PRESSURE_SLEEPING;
}

#ifdef __cplusplus
}
#endif
