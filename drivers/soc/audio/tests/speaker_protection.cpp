// SPDX-License-Identifier: BSD-2-Clause-Patent
// SpeakerProtection.h: full level only while the DSP follows both voice coils.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include "SpeakerProtection.h"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); exit(1); } } while (0)
using erhai::SpeakerProtection;

static const uint8_t *text(const char *s) { return reinterpret_cast<const uint8_t *>(s); }
static bool calibrate(SpeakerProtection &p, const char *re, const char *f0) {
    return p.calibrate(text(re), uint32_t(strlen(re)), text(f0), uint32_t(strlen(f0)));
}
static bool read(SpeakerProtection &p, unsigned top, unsigned bottom) {   // milliohm
    int32_t state[AR_SPEAKERS][AR_SPEAKER_STATE_WORDS] = {};
    state[0][0] = int32_t(top * 4096 / 1000);
    state[1][0] = int32_t(bottom * 4096 / 1000);
    return p.answered(state);
}
static ArSeq ended(int error) {
    ArSeq s = {};
    s.error = error;
    return s;
}

int main() {
    SpeakerProtection p;
    CHECK(!p.use());
    for (const char *bad : {"", "      6000", "      6000      610", "      6000      6x00", "                6100", "      6000      9000", "      6000        61"})
        CHECK(!calibrate(p, bad, "       750       760") && p.state == p.None);
    CHECK(!calibrate(p, "      6000      6100", "       750          ") && !calibrate(p, "      6000      6100", "       750         0"));
    CHECK(calibrate(p, "      6000      6100", "       750       760"));
    CHECK(p.use() && p.unit.resistance[0] == 6000 && p.unit.resistance[1] == 6100 && p.unit.resonance[0] == 750 && p.unit.resonance[1] == 760);

    // Held until both readings are plausible and have moved.
    CHECK(p.gain(p.kFull) == SpeakerProtection::kHeld);
    CHECK(p.gain(SpeakerProtection::kHeld - 1) == SpeakerProtection::kHeld - 1 && !p.gain(0));   // below the ceiling the volume alone counts
    read(p, 6010, 6090);
    CHECK(p.state == p.Trying);
    read(p, 6010, 6090);
    CHECK(p.state == p.Trying);
    read(p, 6020, 6090);
    CHECK(p.state == p.Trying);
    read(p, 6030, 6100);
    CHECK(p.state == p.On);
    // Up in steps no ear hears, then full.
    int32_t last = SpeakerProtection::kHeld;
    unsigned periods = 0;
    for (int32_t g; (g = p.gain(p.kFull)) != SpeakerProtection::kFull; last = g, ++periods) CHECK(g > last && g - last < 700 && periods < 100);
    CHECK(periods > 20);
    CHECK(p.gain(SpeakerProtection::kHeld + 1) == SpeakerProtection::kHeld + 1);
    // Silence stands still, a warm coil reads high: neither is a loss.
    read(p, 6030, 6100);
    read(p, 8000, 8200);
    CHECK(p.state == p.On && p.gain(p.kFull) == SpeakerProtection::kFull);
    // An open or a shorted coil, a refusal: down at once, and up again only by two readings a coil can have.
    read(p, 20000, 6100);
    CHECK(p.state == p.Trying && p.gain(p.kFull) == SpeakerProtection::kHeld);
    read(p, 6040, 6110);
    CHECK(p.state == p.Trying);
    read(p, 6050, 6100);
    CHECK(p.state == p.On);
    read(p, 6040, 1000);
    CHECK(p.state == p.Trying);
    read(p, 6050, 6100);
    CHECK(p.answered(nullptr));
    CHECK(read(p, 6060, 6110) && p.state == p.Trying);
    read(p, 6070, 6120);
    CHECK(p.state == p.On);

    // The end of a stream keeps it, and the next one's first reading is not held against the last one's.
    p.closed(ended(ArSeqOk));
    p.closed(ended(ArSeqErrAbort));
    CHECK(p.use() && p.state == p.On);
    // A graph that worked and failed: the next one has to show it anew, and one that fails before is the last.
    p.closed(ended(ArSeqErrTimeout));
    CHECK(p.use() && p.state == p.Trying && p.gain(p.kFull) == SpeakerProtection::kHeld);
    read(p, 6080, 6130);
    p.closed(ended(ArSeqOk));
    read(p, 6090, 6140);
    CHECK(p.state == p.Trying);
    read(p, 6090, 6140);
    CHECK(p.state == p.Trying);
    p.closed(ended(ArSeqErrLocal));
    CHECK(p.state == p.Off && !p.use());

    // Shown nothing for five seconds, by refusals or by readings no coil has; silence does not count.
    for (int kind = 0; kind < 3; ++kind) {
        SpeakerProtection q;
        CHECK(calibrate(q, "      6000      6100", "       750       760"));
        for (unsigned i = 0; i < 2 * SpeakerProtection::kPatience; ++i) {
            const bool goOn = kind == 0 ? q.answered(nullptr) : kind == 1 ? read(q, 100 + i, 200 + i) : read(q, 6000, 6100);
            CHECK(goOn == (kind == 2 || i + 1 < SpeakerProtection::kPatience) && q.state == q.Trying);
        }
    }
    // The DSP's start value, then the factory's: a step, not a measurement.
    SpeakerProtection z;
    CHECK(calibrate(z, "      6000      6100", "       750       760"));
    read(z, 0, 0);
    for (unsigned i = 0; i < 100; ++i) read(z, 6000, 6100);
    CHECK(z.state == z.Trying);
    puts("PASS speaker protection");
}
