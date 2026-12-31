// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "CameraHw.h"
#include "Sm8750CameraABI.h"
#include <stddef.h>
namespace sm8750camera {
// Caller holds the service lock. A held slot can never be overwritten by DMA
// or reused until the consumer releases the exact sequence it received.
enum LiveSlotState { slotFree, slotWriting, slotReady, slotHeld };
inline unsigned leaseOldest(LiveSlotState *state, const Sm8750CameraLiveFrame *frames) {
    unsigned best=kSm8750CameraSlots;
    for (unsigned i=0;i<kSm8750CameraSlots;++i)
        if (state[i]==slotReady && (best==kSm8750CameraSlots || frames[i].sequence<frames[best].sequence)) best=i;
    if (best<kSm8750CameraSlots) state[best]=slotHeld;
    return best;
}
inline bool releaseLease(LiveSlotState *state, const Sm8750CameraLiveFrame *frames, const Sm8750CameraLiveReleaseArgs &arg) {
    if (arg.version!=kSm8750CameraLiveVersion || arg.slot>=kSm8750CameraSlots || state[arg.slot]!=slotHeld ||
        frames[arg.slot].sequence!=arg.sequence) return false;
    state[arg.slot]=slotFree;
    return true;
}
static_assert(kSm8750CameraLiveStart==2 && kSm8750CameraLiveStop==3 && kSm8750CameraLiveInfo==4 &&
              kSm8750CameraLiveWait==5 && kSm8750CameraLiveRelease==6 && kSm8750CameraLiveLens==7, "UserClient method ABI");
static_assert(sizeof(Sm8750CameraLiveStartArgs)==8 && sizeof(Sm8750CameraLiveReleaseArgs)==16, "Request ABI");
static_assert(sizeof(Sm8750CameraLiveFrame)==80 && offsetof(Sm8750CameraLiveFrame,sequence)==48, "Frame ABI");
static_assert(sizeof(Sm8750CameraLiveStatus)==56, "Status ABI");
static_assert(sizeof(Sm8750CameraLiveLensArgs)==8 && sizeof(Sm8750CameraLiveLensState)==32, "Lens ABI");
}

namespace sm8750camera {
inline bool validAntiBandingHz(uint32_t hz) { return hz == 0u || hz == 50u || hz == 60u; }
inline Sm8750CameraLiveFrame describeLiveFrame(const Sensor &s, uint32_t slot, uint32_t width, uint32_t height,
    uint32_t bytes, uint32_t exposure, uint32_t gain, uint64_t sequence, uint64_t sof, uint64_t drops, uint32_t turn) {
    return {kSm8750CameraLiveVersion,s.position,slot,width,height,bytes/height,s.chip->bayer,kRawBlack,
            exposure,gain,erhaicamera::kGainOne,bytes,sequence,sof,drops,turn,1000000000u/(30*s.chip->lines)};
}
}
