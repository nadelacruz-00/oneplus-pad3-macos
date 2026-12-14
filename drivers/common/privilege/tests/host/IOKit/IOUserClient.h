// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host stand-in for what CallerPrivilege.h takes from <IOKit/IOUserClient.h>. clientHasPrivilege answers from a mock
// task as XNU does (iokit/Kernel/IOUserClient.cpp:1500-1532): "root" when the effective UID is 0, "console" when the
// UID is the console user's and that user is on the console, kIOReturnUnsupported for any other name.
#pragma once
#include <stdint.h>
#include <string.h>

typedef int32_t IOReturn;
#define kIOReturnSuccess 0
#define kIOReturnNotPrivileged ((IOReturn)0xe00002c1)
#define kIOReturnUnsupported ((IOReturn)0xe00002c7)
#define kIOClientPrivilegeAdministrator "root"

struct MockTask {
    uint32_t uid;                      // effective UID in the task's security token
    uint32_t consoleUid;               // the IOConsoleUsers entry's kCGSSessionUserIDKey
    bool onConsole;                    // ... and its kCGSSessionOnConsoleKey
};
typedef MockTask *task_t;

struct IOUserClient {
    static IOReturn clientHasPrivilege(void *securityToken, const char *privilegeName) {
        const MockTask *t = static_cast<const MockTask *>(securityToken);
        if (!strcmp(privilegeName, kIOClientPrivilegeAdministrator))
            return t->uid == 0 ? kIOReturnSuccess : kIOReturnNotPrivileged;
        if (!strcmp(privilegeName, "console"))
            return t->uid == t->consoleUid && t->onConsole ? kIOReturnSuccess : kIOReturnNotPrivileged;
        return kIOReturnUnsupported;
    }
};
