// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <IOKit/IOService.h>

// The class of Apple's SoC devices, defined by ARMPlatformStandIn.
class AppleARMIODevice : public IOService {
    OSDeclareDefaultStructors(AppleARMIODevice)
};
