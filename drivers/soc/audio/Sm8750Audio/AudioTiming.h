/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* IOAudio2's `io buffer frame size` is the HAL ring modulus. It is
 * independent of both the selected HAL callback size and our kernel batching.
 * Keep the published geometry fixed across StartIO and control notifications;
 * the runtime switch changes only the reader's 5/10 ms cadence. */
#ifndef SM8750_AUDIO_TIMING_H
#define SM8750_AUDIO_TIMING_H
#include <stdint.h>

#define SM8750_AUDIO_RATE 48000u
#define SM8750_AUDIO_LEGACY_PERIOD_FRAMES 240u
#define SM8750_AUDIO_PERIOD_FRAMES 480u
#define SM8750_AUDIO_RING_FRAMES (32u * SM8750_AUDIO_LEGACY_PERIOD_FRAMES)
#define SM8750_AUDIO_ZERO_TIME_PERIOD SM8750_AUDIO_RING_FRAMES
#define SM8750_AUDIO_ENGINE_LATENCY_FRAMES SM8750_AUDIO_LEGACY_PERIOD_FRAMES
#define SM8750_AUDIO_SAFETY_FRAMES (2u * SM8750_AUDIO_LEGACY_PERIOD_FRAMES)
#define SM8750_AUDIO_IN_FLIGHT 4u
#define SM8750_AUDIO_TIMING_LEGACY 0u
#define SM8750_AUDIO_TIMING_NEW 1u
#define SM8750_AUDIO_RING_CONTRACT "fixed-ring7680:fifo4096:batch240-480"

typedef struct {
    uint32_t ringFrames, periodFrames, zeroTimePeriod, ioBufferFrames, latency, safetyOffset;
    const char *contract;
} Sm8750AudioTiming;

static inline const Sm8750AudioTiming *sm8750_audio_timing_profile(uint32_t mode)
{
    static const Sm8750AudioTiming profiles[2] = {
        {SM8750_AUDIO_RING_FRAMES, SM8750_AUDIO_LEGACY_PERIOD_FRAMES, SM8750_AUDIO_ZERO_TIME_PERIOD,
         SM8750_AUDIO_RING_FRAMES, SM8750_AUDIO_ENGINE_LATENCY_FRAMES, SM8750_AUDIO_SAFETY_FRAMES,
         "ring7680/period240/zero7680/ioring7680"},
        {SM8750_AUDIO_RING_FRAMES, SM8750_AUDIO_PERIOD_FRAMES, SM8750_AUDIO_ZERO_TIME_PERIOD,
         SM8750_AUDIO_RING_FRAMES, SM8750_AUDIO_ENGINE_LATENCY_FRAMES, SM8750_AUDIO_SAFETY_FRAMES,
         "ring7680/period480/zero7680/ioring7680"},
    };
    return &profiles[mode == SM8750_AUDIO_TIMING_NEW ? 1 : 0];
}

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
