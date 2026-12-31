// SPDX-License-Identifier: BSD-2-Clause-Patent
// What SpeakerAmps.cpp needs to know about an Awinic amplifier. The id, status and control registers and the two power bits are the
// family's; everything else is the chip's.
#pragma once
#include <stdint.h>
#include "ErhaiAudioBoard.h"

namespace erhai {
constexpr unsigned kAmps = sizeof(erhai_amps) / sizeof(*erhai_amps);
constexpr unsigned kAmpId = 0, kAmpStatus = 1, kAmpControl = 4;
constexpr unsigned kAmpPowerDown = 1, kAmpStageDown = 2;   // of kAmpControl

constexpr bool ampReady(unsigned status, unsigned mask) { return (status & mask) == mask; }

struct AmpChip {
    unsigned id;
    unsigned mute;                         // of kAmpControl
    unsigned feedbackRegister, feedback;   // current and voltage sense on the link's data line in; 0: left off
    unsigned ready, boosted;               // kAmpStatus before and after the power stage is on, read up to `reads` times 2 ms apart
    unsigned reads;
    unsigned voltageOffset;                // register whose low byte is the voltage sense's zero, signed, in half steps; 0: none
    bool (*preset)(unsigned n);            // the stock Music profile, powered down and muted
    bool (*configure)(unsigned n);         // the link's format, where the profile does not hold it
    bool (*started)(unsigned n);           // once the power stage is on
};
extern const AmpChip aw88261, aw88461;

// Amplifier n of erhai_amps, 16-bit registers. SpeakerAmps.cpp holds the bus from the first access to the end of its sequence.
bool ampRead(unsigned n, unsigned reg, unsigned &value);
bool ampWrite(unsigned n, unsigned reg, unsigned value);
bool ampUpdate(unsigned n, unsigned reg, unsigned keep, unsigned value);
}
