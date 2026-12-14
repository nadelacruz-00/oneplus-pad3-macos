// SPDX-License-Identifier: BSD-2-Clause-Patent
// copyClientEntitlement as XNU answers it: the value retained, or null; booleans are the kOSBoolean singletons.
#pragma once
#include <string.h>

inline int gOutstanding;

struct OSObject {
    bool heap;
    void release() {
        --gOutstanding;
        if (heap) delete this;
    }
};
inline OSObject gTrue{false}, gFalse{false};
#define kOSBooleanTrue (&gTrue)
#define kOSBooleanFalse (&gFalse)

enum class DriverHost { Absent, True, False, String };
struct MockTask {
    DriverHost driverHost;
    bool platform;
};
typedef MockTask *task_t;

struct IOUserClient {
    static OSObject *copyClientEntitlement(task_t task, const char *name) {
        if (strcmp(name, "com.apple.private.audio.driver-host") || task->driverHost == DriverHost::Absent)
            return nullptr;
        ++gOutstanding;
        if (task->driverHost == DriverHost::True) return kOSBooleanTrue;
        if (task->driverHost == DriverHost::False) return kOSBooleanFalse;
        return new OSObject{true};
    }
};
