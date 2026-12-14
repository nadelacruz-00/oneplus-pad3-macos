// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "AudioDriverHost.h"
#include <stdio.h>
#include <stdlib.h>

static int failures;
static void expect(const char *what, MockTask task, bool want) {
    const AudioDriverHost got = audioDriverHost(&task);
    if (got.allowed() != want) {
        printf("FAIL %s: %s, expected %s\n", what, got.allowed() ? "opens" : "refused", want ? "opens" : "refused");
        failures++;
    }
    if (got.entitled != (task.driverHost == DriverHost::True || task.driverHost == DriverHost::String) ||
        got.platform != task.platform) {
        printf("FAIL %s: entitlement %d platform %d reported\n", what, got.entitled, got.platform);
        failures++;
    }
}

int main() {
    expect("HAL host", {DriverHost::True, true}, true);
    // IOAudio2Family refuses only a missing or false value.
    expect("HAL host, value not a boolean", {DriverHost::String, true}, true);
    expect("ad-hoc program", {DriverHost::Absent, false}, false);
    expect("ad-hoc program claiming it", {DriverHost::True, false}, false);
    expect("platform code without it", {DriverHost::Absent, true}, false);
    expect("platform code with it false", {DriverHost::False, true}, false);
    if (gOutstanding) {
        printf("FAIL %d entitlement value(s) not released\n", gOutstanding);
        failures++;
    }
    if (failures) return EXIT_FAILURE;
    printf("audio driver host: ok\n");
    return 0;
}
