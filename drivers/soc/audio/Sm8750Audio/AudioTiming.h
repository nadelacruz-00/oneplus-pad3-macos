/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* IOAudio2's `io buffer frame size` is the modulus of the HAL's ring, whatever callback size it chose: what is published here stays
 * fixed across StartIO and control notifications. */
#ifndef SM8750_AUDIO_TIMING_H
#define SM8750_AUDIO_TIMING_H
#include <stdint.h>

#define SM8750_AUDIO_RATE 48000u
#define SM8750_AUDIO_PERIOD_FRAMES 240u   /* 5 ms: what the engine moves at a time */
#define SM8750_AUDIO_RING_FRAMES (32u * SM8750_AUDIO_PERIOD_FRAMES)   /* the io buffer, and how far apart zero time stamps are */
#define SM8750_AUDIO_LATENCY_FRAMES SM8750_AUDIO_PERIOD_FRAMES
#define SM8750_AUDIO_SAFETY_FRAMES (2u * SM8750_AUDIO_PERIOD_FRAMES)

static inline uint32_t sm8750_audio_ring_segment(uint32_t frame, uint32_t count, uint32_t ring_frames)
{
    const uint32_t at = frame % ring_frames;
    const uint32_t room = ring_frames - at;
    return count < room ? count : room;
}

static inline void sm8750_audio_copy_to_ring(int16_t *ring, uint32_t ring_frames, uint32_t frame,
                                            const int16_t *src, uint32_t count, uint32_t channels)
{
    uint32_t done = 0;
    while (done < count) {
        const uint32_t n = sm8750_audio_ring_segment(frame + done, count - done, ring_frames);
        for (uint32_t i = 0; i < n; ++i)
            for (uint32_t c = 0; c < channels; ++c)
                ring[((frame + done + i) % ring_frames) * channels + c] = src[(done + i) * channels + c];
        done += n;
    }
}

static inline void sm8750_audio_copy_from_ring(int16_t *dst, const int16_t *ring, uint32_t ring_frames, uint32_t frame,
                                              uint32_t count, uint32_t channels)
{
    uint32_t done = 0;
    while (done < count) {
        const uint32_t n = sm8750_audio_ring_segment(frame + done, count - done, ring_frames);
        for (uint32_t i = 0; i < n; ++i)
            for (uint32_t c = 0; c < channels; ++c)
                dst[(done + i) * channels + c] = ring[((frame + done + i) % ring_frames) * channels + c];
        done += n;
    }
}

static inline void sm8750_audio_zero_ring(int16_t *ring, uint32_t ring_frames, uint32_t frame,
                                         uint32_t count, uint32_t channels)
{
    uint32_t done = 0;
    while (done < count) {
        const uint32_t n = sm8750_audio_ring_segment(frame + done, count - done, ring_frames);
        for (uint32_t i = 0; i < n; ++i)
            for (uint32_t c = 0; c < channels; ++c)
                ring[((frame + done + i) % ring_frames) * channels + c] = 0;
        done += n;
    }
}

#endif
