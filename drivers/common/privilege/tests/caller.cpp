// SPDX-License-Identifier: BSD-2-Clause-Patent
// callerPrivilege against a stand-in clientHasPrivilege that answers as XNU does. Build:
// c++ -std=c++17 -fsanitize=address,undefined -Ihost caller.cpp
#include "../CallerPrivilege.h"
#include <stdio.h>
#include <stdlib.h>

static int failures;
static void expect(const char *what, MockTask task, CallerPrivilege want) {
    static const char *name[] = {"None", "Console", "Root"};
    const CallerPrivilege got = callerPrivilege(&task);
    if (got == want) return;
    printf("FAIL %s: %s, expected %s\n", what, name[int(got)], name[int(want)]);
    failures++;
}

int main() {
    // The tablet's user is UID 501 and on the console unless a case says otherwise.
    expect("root", {0, 501, true}, CallerPrivilege::Root);
    expect("root, nobody on the console", {0, 501, false}, CallerPrivilege::Root);
    expect("console user", {501, 501, true}, CallerPrivilege::Console);
    expect("console user switched away", {501, 501, false}, CallerPrivilege::None);
    expect("another user", {502, 501, true}, CallerPrivilege::None);
    expect("nobody", {4294967294u, 501, true}, CallerPrivilege::None);
    if (failures) return EXIT_FAILURE;
    printf("caller privilege: ok\n");
    return 0;
}
