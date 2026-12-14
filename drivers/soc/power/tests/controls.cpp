// SPDX-License-Identifier: BSD-2-Clause-Patent
// Who may set ErhaiPower's charge controls. ErhaiPower stores a control only when judgeControls answers Apply, so a
// refused request leaves both values as they were. Build:
// c++ -std=c++17 -fsanitize=address,undefined -I.. -I../protocol -I../../../common/privilege/tests/host controls.cpp
#include "ChargeControls.h"
#include <stdio.h>
#include <stdlib.h>
using namespace erhaipower;

static const CallerPrivilege nobody = CallerPrivilege::None, console = CallerPrivilege::Console,
                             root = CallerPrivilege::Root;

static ControlRequest limit(uint64_t v) {
    ControlRequest r; r.limit = r.limitNumber = true; r.limitValue = v; return r;
}
static ControlRequest suspend(uint64_t v) {
    ControlRequest r; r.suspend = r.suspendNumber = true; r.suspendValue = v; return r;
}
static ControlRequest both(uint64_t l, uint64_t s) {
    ControlRequest r = limit(l); r.suspend = r.suspendNumber = true; r.suspendValue = s; return r;
}
static int failures;
static void expect(const char *what, ControlAnswer got, ControlAnswer want) {
    static const char *name[] = {"Apply", "BadArgument", "NotPrivileged"};
    if (got == want) return;
    printf("FAIL %s: %s, expected %s\n", what, name[int(got)], name[int(want)]);
    failures++;
}

int main() {
    const ControlAnswer apply = ControlAnswer::Apply, bad = ControlAnswer::BadArgument,
                        denied = ControlAnswer::NotPrivileged;

    // A process that is neither root nor the console user changes nothing, whatever it sends.
    expect("nobody limit", judgeControls(limit(80), nobody), denied);
    expect("nobody limit off", judgeControls(limit(0), nobody), denied);
    expect("nobody suspend", judgeControls(suspend(1), nobody), denied);
    expect("nobody resume", judgeControls(suspend(0), nobody), denied);
    expect("nobody both", judgeControls(both(80, 1), nobody), denied);
    expect("nobody bad limit", judgeControls(limit(30), nobody), denied);

    // The console user, as the menu bar agent runs: the limit, not the input.
    expect("console limit", judgeControls(limit(80), console), apply);
    expect("console limit off", judgeControls(limit(0), console), apply);
    expect("console limit full", judgeControls(limit(100), console), apply);
    expect("console suspend", judgeControls(suspend(1), console), denied);
    expect("console resume", judgeControls(suspend(0), console), denied);
    // The limit in the same request is not taken either.
    expect("console both", judgeControls(both(80, 0), console), denied);

    // Root, as a test tool over the development shell.
    expect("root limit", judgeControls(limit(75), root), apply);
    expect("root suspend", judgeControls(suspend(1), root), apply);
    expect("root resume", judgeControls(suspend(0), root), apply);
    expect("root both", judgeControls(both(80, 1), root), apply);

    // Values are checked for every key before any is stored.
    expect("limit below range", judgeControls(limit(54), root), bad);
    expect("limit above range", judgeControls(limit(101), root), bad);
    expect("limit wraps to 80", judgeControls(limit((uint64_t(1) << 32) + 80), console), bad);
    expect("suspend 2", judgeControls(suspend(2), root), bad);
    expect("good limit, bad suspend", judgeControls(both(80, 2), root), bad);
    ControlRequest text = limit(80); text.limitNumber = false;
    expect("limit not a number", judgeControls(text, console), bad);
    expect("no control", judgeControls(ControlRequest(), root), bad);

    if (failures) return EXIT_FAILURE;
    printf("controls: ok\n");
    return 0;
}
