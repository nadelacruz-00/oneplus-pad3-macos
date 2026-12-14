// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "ThermalNotifyMap.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#define CHECK(cond)                                                                                    \
    do {                                                                                               \
        if (!(cond)) {                                                                                 \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                            \
            abort();                                                                                   \
        }                                                                                              \
    } while (0)

int main(void)
{
    // An unknown state (no service, or none reported yet) is not Nominal and is never posted.
    CHECK(erhai_thermal_pressure_from_state(-1) == ERHAI_THERMAL_PRESSURE_UNKNOWN);
    CHECK(!erhai_thermal_pressure_should_post(ERHAI_OSX_THERMAL_PRESSURE_TRAPPING, erhai_thermal_pressure_from_state(-1)));
    CHECK(!erhai_thermal_pressure_should_post(ERHAI_THERMAL_PRESSURE_UNKNOWN, ERHAI_THERMAL_PRESSURE_UNKNOWN));
    // A service back after being unknown posts its level, Nominal included.
    CHECK(erhai_thermal_pressure_should_post(ERHAI_THERMAL_PRESSURE_UNKNOWN, ERHAI_OSX_THERMAL_PRESSURE_NOMINAL));
    CHECK(!erhai_thermal_pressure_should_post(ERHAI_OSX_THERMAL_PRESSURE_MODERATE, ERHAI_OSX_THERMAL_PRESSURE_MODERATE));
    CHECK(erhai_thermal_pressure_from_state(0) == 0ULL);
    CHECK(erhai_thermal_pressure_from_state(1) == 1ULL);
    // Serious needs Trapping: Foundation reports Heavy as Fair.
    CHECK(erhai_thermal_pressure_from_state(2) == ERHAI_OSX_THERMAL_PRESSURE_TRAPPING);
    CHECK(erhai_thermal_pressure_from_state(3) == 4ULL);
    CHECK(erhai_thermal_pressure_from_state(99) == 4ULL);

    uint64_t prev = 0;
    for (int64_t s = 0; s <= 4; ++s) {
        const uint64_t cur = erhai_thermal_pressure_from_state(s);
        CHECK(cur >= prev);
        prev = cur;
    }
    return 0;
}
