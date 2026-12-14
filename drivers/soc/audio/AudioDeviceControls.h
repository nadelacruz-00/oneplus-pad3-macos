// SPDX-License-Identifier: BSD-2-Clause-Patent
// Level and mute set on the device itself are the console user's or root's; the HAL sets them through its user client.
// The hog owner alone is taken from anyone, as IOAudio2Device::setProperties takes it in macOS 27.3.
#pragma once
#include "../../common/privilege/CallerPrivilege.h"

inline bool audioDeviceControlsAllowed(bool setsLevelOrMute, CallerPrivilege who) {
    return !setsLevelOrMute || who != CallerPrivilege::None;
}
