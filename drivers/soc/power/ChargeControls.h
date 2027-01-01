// SPDX-License-Identifier: BSD-2-Clause-Patent
// The charge controls ErhaiPower takes through IORegistryEntrySetCFProperties, and who may set them. The caller
// is judged by the credentials of its task (CallerPrivilege.h), never by its name:
// - erhai-charge-limit (0, or 55..100 %): root, or the user logged in at the console, as for the boot mailbox's
//   request-next: the limit is the device owner's choice, made from the owner's login session.
// - erhai-charge-hold (0 or 1): the same callers. Charging stops at the level of now, or at the limit if that is lower,
//   and the charger powers the tablet. The limit itself stays as it is, and unplugging ends the hold.
// - erhai-input-suspend (seconds, 0 ends it): root only. It holds the charger input off so that a test over a USB cable
//   runs on the battery. The driver ends it by itself and keeps the system awake until then: the test may be what fails.
// A request is judged whole before anything changes: a key the caller may not set, or a bad value, refuses all of it.
#pragma once
#include <stdint.h>
#include "ChargeModel.h"
#include "PowerValues.h"
#include "../../common/privilege/CallerPrivilege.h"

namespace erhaipower {
struct ControlRequest {
    bool limit = false, hold = false, suspend = false;                   // the key is in the dictionary
    bool limitNumber = false, holdNumber = false, suspendNumber = false; // its value is an OSNumber
    uint64_t limitValue = 0, holdValue = 0, suspendValue = 0;
};

// Set by a caller's thread, read by the worker. Times are of the clock that goes on in a sleep.
struct InputHold {
    static constexpr uint64_t kMaxSeconds = 12 * 3600;   // a night's test
    uint64_t until = 0;
    void set(uint64_t seconds, uint64_t nowMs) {
        __atomic_store_n(&until, seconds ? nowMs + seconds * 1000 : 0, __ATOMIC_RELAXED);
    }
    bool held(uint64_t nowMs) const { return nowMs < __atomic_load_n(&until, __ATOMIC_RELAXED); }
    // It ends for good before the battery gets to the level where the system goes to its emergency sleep.
    void battery(int64_t percent) { if (percent <= kWarnPercent) set(0, 0); }
};

enum class ControlAnswer { Apply, BadArgument, NotPrivileged };

inline ControlAnswer judgeControls(const ControlRequest &r, CallerPrivilege who) {
    if (!r.limit && !r.hold && !r.suspend) return ControlAnswer::BadArgument;
    if (((r.limit || r.hold) && who == CallerPrivilege::None) || (r.suspend && who != CallerPrivilege::Root))
        return ControlAnswer::NotPrivileged;
    if (r.limit && (!r.limitNumber || r.limitValue > ChargeModel::kLimitMax ||
                    !ChargeModel::validLimit(unsigned(r.limitValue))))
        return ControlAnswer::BadArgument;
    if (r.hold && (!r.holdNumber || r.holdValue > 1)) return ControlAnswer::BadArgument;
    if (r.suspend && (!r.suspendNumber || r.suspendValue > InputHold::kMaxSeconds)) return ControlAnswer::BadArgument;
    return ControlAnswer::Apply;
}
}
