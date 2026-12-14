// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "AudioDeviceControls.h"
#include <stdio.h>
#include <stdlib.h>

static int failures;
static void expect(const char *what, bool got, bool want) {
    if (got == want) return;
    printf("FAIL %s: %s, expected %s\n", what, got ? "taken" : "refused", want ? "taken" : "refused");
    failures++;
}

int main() {
    const CallerPrivilege nobody = CallerPrivilege::None, console = CallerPrivilege::Console, root = CallerPrivilege::Root;
    expect("nobody, level or mute", audioDeviceControlsAllowed(true, nobody), false);
    expect("nobody, hog owner only", audioDeviceControlsAllowed(false, nobody), true);
    expect("console user, level or mute", audioDeviceControlsAllowed(true, console), true);
    expect("root, level or mute", audioDeviceControlsAllowed(true, root), true);
    if (failures) return EXIT_FAILURE;
    printf("audio device controls: ok\n");
    return 0;
}
