// SPDX-License-Identifier: BSD-2-Clause-Patent
// The port owner's half of the switch: what the SBU pair carries. D+/D-: Sm8750Usbss.h.
#pragma once
#include "UsbssSwitch.h"

namespace sm8750usbhost {
int routeSbu(sm8750usbss::Aux aux);
}
