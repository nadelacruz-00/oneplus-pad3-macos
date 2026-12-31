/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Replay HAL's independently cached modulo-write contract against the device
 * reader, including the former small-prefix failure. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../AudioTiming.h"

static unsigned checks;
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "timing_host:%d: %s\n", __LINE__, #x); return 1; } ++checks; } while (0)
static int16_t ring[65536u * 2u], src[1024u * 2u], dst[SM8750_AUDIO_PERIOD_FRAMES * 2u];
static int16_t sample(uint32_t frame) { return (int16_t)(1u + frame % 30000u); }

static int replay(uint32_t halRing, uint32_t readerRing, uint32_t io, int good)
{
    uint32_t matched = 0, nonzero = 0, read = 0;
    memset(ring, 0, sizeof ring);
    /* HAL output time is ahead of now by safety plus the selected callback.
     * Only the advertised ring is used for its modulo, not the mapped size. */
    const uint32_t lead = SM8750_AUDIO_SAFETY_FRAMES + io;
    for (uint32_t now = 0; now < 12u * SM8750_AUDIO_RATE; ++now) {
        if (now % io == 0) {
            const uint32_t first = now + lead;
            for (uint32_t i = 0; i < io; ++i) {
                src[2u*i] = sample(first + i);
                src[2u*i+1u] = (int16_t)-src[2u*i];
            }
            /* Independent of the reader helpers, as in HAL's split memcpy. */
            uint32_t at = first % halRing, n = io < halRing - at ? io : halRing - at;
            memcpy(ring + 2u*at, src, n * 4u);
            if (n < io) memcpy(ring, src + 2u*n, (io - n) * 4u);
        }
        if (now && now % SM8750_AUDIO_PERIOD_FRAMES == 0) {
            const uint32_t first = now - SM8750_AUDIO_PERIOD_FRAMES;
            sm8750_audio_copy_from_ring(dst, ring, readerRing, first, SM8750_AUDIO_PERIOD_FRAMES, 2);
            sm8750_audio_zero_ring(ring, readerRing, first, SM8750_AUDIO_PERIOD_FRAMES, 2);
            if (first >= lead) {
                for (uint32_t i = 0; i < SM8750_AUDIO_PERIOD_FRAMES; ++i) {
                    ++read;
                    nonzero += dst[2u*i] != 0;
                    matched += dst[2u*i] == sample(first+i) && dst[2u*i+1u] == -sample(first+i);
                }
            }
        }
    }
    if (good) CHECK(matched == read && read > 500000u);
    else CHECK(nonzero < read / 8u && matched < read / 8u);
    printf("HAL replay: published-ring=%u callback=%u reader-ring=%u matched=%u/%u nonzero=%u (%s)\n",
           halRing, io, readerRing, matched, read, nonzero, good ? "continuous" : "old failure rejected");
    return 0;
}

int main(void)
{
    CHECK(SM8750_AUDIO_RING_FRAMES * 3u / 8u >= 1024u); /* HAL's real maximum callback */
    const uint32_t callbacks[] = {64, 128, 256, 512, 1024};
    for (unsigned i = 0; i < sizeof callbacks / sizeof callbacks[0]; ++i)
        CHECK(replay(SM8750_AUDIO_RING_FRAMES, SM8750_AUDIO_RING_FRAMES, callbacks[i], 1) == 0);
    CHECK(replay(240, SM8750_AUDIO_RING_FRAMES, 64, 0) == 0);
    CHECK(replay(240, 65536, 64, 0) == 0);
    puts("Sm8750Audio HAL-ring contract replay passed");
    return 0;
}
