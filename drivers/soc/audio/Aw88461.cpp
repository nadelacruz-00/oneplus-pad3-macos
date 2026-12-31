// SPDX-License-Identifier: GPL-2.0-only
// The AW88461 (id 0x2308). Registers from aw882xx_pid_2308_reg.h of the vendor's aw882xx driver (OnePlusOSS
// android_kernel_modules_and_devicetree_oneplus_sm8750 d50b305f7da9e14715a25120a4ac7b1a4b8b97c3).
#include "AmpChip.h"
#include "AwProfile.h"
namespace erhai {
namespace {
constexpr unsigned kInterruptMask=3, kVolume=5, kAttenuation=0x3ff, kVoltageOffset=0x7a;
constexpr unsigned kMute=1u<<15|1u<<8, kFeedback=1u<<13;
constexpr unsigned kPllLocked=1, kClockStable=1u<<4, kBoostDone=1u<<9;
bool preset(unsigned n) {
    const unsigned least=erhai_amp_attenuation[erhai_amps[n].channel];
    for(auto entry:profile[erhai_amps[n].channel]) {
        unsigned value=entry.value;
        switch(entry.reg) {
        case kInterruptMask: value=0xffff; break;
        case kAmpControl: value=(value&~kFeedback)|kMute|kAmpPowerDown|kAmpStageDown; break;
        case kVolume: if((value&kAttenuation)<least) value=(value&~kAttenuation)|least; break;
        }
        if(!ampWrite(n,entry.reg,value)) return false;
    }
    return true;
}
}
extern const AmpChip aw88461 = {
    0x2308, kMute, kAmpControl, kFeedback, kPllLocked|kClockStable, kPllLocked|kClockStable|kBoostDone, 50, kVoltageOffset, preset, nullptr, nullptr,
};
}
