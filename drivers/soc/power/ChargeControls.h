// SPDX-License-Identifier: BSD-2-Clause-Patent
// The two charge controls ErhaiPower takes through IORegistryEntrySetCFProperties, and who may set them. The caller
// is judged by the credentials of its task (CallerPrivilege.h), never by its name:
// - erhai-charge-limit (0, or 55..100 %): root, or the user logged in at the console, as for the boot mailbox's
//   request-next: the limit is the device owner's choice, made from the owner's login session.
// - erhai-input-suspend (0 or 1): root only. It holds the charger input off so that a power measurement over a USB
//   cable runs on the battery; nothing outside such a test sets it.
// A request is judged whole before anything changes: a key the caller may not set, or a bad value, refuses all of it.
#pragma once
#include <stdint.h>
#include "ChargeModel.h"
#include "../../common/privilege/CallerPrivilege.h"

namespace erhaipower {
struct ControlRequest {
    bool limit = false, suspend = false;             // the key is in the dictionary
    bool limitNumber = false, suspendNumber = false; // its value is an OSNumber
    uint64_t limitValue = 0, suspendValue = 0;
};
enum class ControlAnswer { Apply, BadArgument, NotPrivileged };

inline ControlAnswer judgeControls(const ControlRequest &r, CallerPrivilege who) {
    if (!r.limit && !r.suspend) return ControlAnswer::BadArgument;
    if ((r.limit && who == CallerPrivilege::None) || (r.suspend && who != CallerPrivilege::Root))
        return ControlAnswer::NotPrivileged;
    if (r.limit && (!r.limitNumber || r.limitValue > ChargeModel::kLimitMax ||
                    !ChargeModel::validLimit(unsigned(r.limitValue))))
        return ControlAnswer::BadArgument;
    if (r.suspend && (!r.suspendNumber || r.suspendValue > 1)) return ControlAnswer::BadArgument;
    return ControlAnswer::Apply;
}
}
