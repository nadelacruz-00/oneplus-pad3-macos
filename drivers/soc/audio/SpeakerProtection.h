// SPDX-License-Identifier: BSD-2-Clause-Patent
// The speakers' protection runs in the audio DSP (Sm8750AudioReach.h) and the amplifiers' attenuation counts on it. The volume goes no
// higher than the board's hold until the DSP has shown that it follows both voice coils, and back there when it refuses a reading or
// gives one no coil has. A graph that goes on without showing it is given up for one without protection. Host-tested.
#pragma once
#include <stdint.h>
#include "AudioSequence.h"
#include "ErhaiAudioBoard.h"

namespace erhai {
class SpeakerProtection {
public:
    static constexpr int32_t kFull=1<<15, kHeld=ERHAI_AUDIO_HOLD_Q15, kStep=(kFull-kHeld)/50+1;   // back up within half a second
    static constexpr unsigned kPatience=10;   // readings in a row, five seconds of them
    enum State { None, Trying, On, Off } state=None;   // no calibration; not shown yet; shown; failed, until the next boot
    ArSpeakerUnit unit={};

    // The factory's measurements as the stock service keeps them: ten characters a channel, right-aligned decimals, milliohm and Hz.
    bool calibrate(const uint8_t *resistance,uint32_t resistanceBytes,const uint8_t *resonance,uint32_t resonanceBytes) {
        ArSpeakerUnit u=unit;
        for(unsigned i=0;i<AR_SPEAKERS;++i) {
            if(!number(resistance,resistanceBytes,i,u.resistance[i]) || !number(resonance,resonanceBytes,i,u.resonance[i])) return false;
            if(u.resistance[i]<ERHAI_AUDIO_RESISTANCE_MIN || u.resistance[i]>ERHAI_AUDIO_RESISTANCE_MAX || !u.resonance[i]) return false;
        }
        unit=u;
        state=Trying;
        return true;
    }
    const ArSpeakerUnit *use() const { return state==Trying || state==On ? &unit : nullptr; }
    // The end of a graph. One that failed before its protection was shown to work is not opened again before the next boot; one that
    // had worked has to show it anew.
    void closed(const ArSeq &seq) {
        seen=false;
        bad=0;
        if(use() && seq.error && seq.error!=ArSeqErrAbort) state=state==On?Trying:Off;
    }
    // The answer to a question, nullptr for a refusal or none. False: neither those nor readings no coil has may last, the tuning in
    // front of the protection can raise the level by itself.
    // Copper gains 0.4 % a degree: half as much again is past any coil that still plays. A reading that stands still proves nothing,
    // it may be the DSP's start value; nor does it speak against the protection, for in silence nothing is measured.
    bool answered(const int32_t (*now)[AR_SPEAKER_STATE_WORDS]) {
        bool sane=now, all=now, any=!now;
        for(unsigned i=0;now && i<AR_SPEAKERS;++i) {
            const int64_t milliohm=int64_t(now[i][0])*1000/4096, rest=unit.resistance[i];
            const bool moved=now[i][0]!=last[i];
            sane=sane && milliohm>=rest*4/5 && milliohm<=rest*3/2;
            all=all && moved;
            any=any || moved;
            last[i]=now[i][0];
        }
        state=sane && (state==On || (seen && all)) ? On : Trying;
        seen=sane;
        if(sane) bad=0;
        else if(any) ++bad;
        return bad<kPatience;
    }
    // The gain of the next period in Q15 at that volume. A ceiling, not an attenuation: the DSP measures no coil that plays quietly, and
    // what is played quietly needs no protection.
    int32_t gain(int32_t volume) {
        const int32_t target=state==On?kFull:kHeld;
        level=target-level>kStep?level+kStep:target;
        return volume<level?volume:level;
    }
private:
    int32_t level=kHeld, last[AR_SPEAKERS]={};
    unsigned bad=0;
    bool seen=false;   // `last` is a reading a coil can have, of this graph
    static bool number(const uint8_t *text,uint32_t bytes,unsigned channel,uint32_t &value) {
        constexpr unsigned width=10;
        if(!text || bytes!=width*AR_SPEAKERS) return false;
        value=0;
        bool any=false;
        for(const uint8_t *p=text+channel*width, *end=p+width;p<end;++p) {
            if(*p==' ' && !any) continue;
            if(*p<'0' || *p>'9' || value>100000) return false;
            value=value*10+(*p-'0');
            any=true;
        }
        return any;
    }
};
}
