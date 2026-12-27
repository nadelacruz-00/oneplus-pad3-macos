// SPDX-License-Identifier: BSD-2-Clause-Patent
// The backlight service of a panel that takes its brightness over DCS (DpuBacklight.cpp), and the panel's worker (DpuSlices.cpp).
#pragma once
#include <IOKit/IOService.h>

void backlightStart(IOService *dpu, uint32_t level);   // the panel shows level: the service appears
void backlightPublish(uint32_t level);                 // what it shows now, 0 off

// The brightness the panel is to follow: its level (power false), or whether it is lit at all. wait: until it does.
IOReturn panelLight(bool power, uint32_t value, bool wait);
