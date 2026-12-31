// SPDX-License-Identifier: BSD-2-Clause-Patent
// From the driver's channel messages to samples on the sound device's clock. No macOS calls, so that the host tests cover it.
#pragma once
#include <math.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

enum { kMicRate = 48000, kMicFrameSamples = 360, kMicRing = 65536 };   // the ring: a power of two, 1.4 s
enum { kMicLead = kMicRate * 14 / 100 };   // audio is placed this far ahead: the longest gap measured is 102 ms

// Calls `frame` with every AAC-ELD frame of the messages, each after its length (16 bits): 04 00 04 00, 58 00 01 00, a length,
// 58 00 01 00, a length, 18 4b, a time (32 bits), then frames of a sample counter (32 bits), a length byte and the data.
typedef void (*MicFrame)(void *context, const uint8_t *data, uint32_t bytes, uint32_t counter);
static inline unsigned MicParse(const uint8_t *b, size_t bytes, MicFrame frame, void *context)
{
  static const uint8_t channel[8] = {4, 0, 4, 0, 0x58, 0, 1, 0};
  unsigned bad = 0;
  for (size_t at = 0; at + 2 <= bytes;) {
    const size_t n = (size_t)(b[at] | b[at + 1] << 8);
    const uint8_t *m = b + at + 2;
    if (n > bytes - at - 2) return bad + 1;
    at += 2 + n;
    if (n < 22 || memcmp(m, channel, sizeof channel) || (size_t)(m[8] | m[9] << 8) + 10 > n) {
      ++bad;
      continue;
    }
    const size_t end = (size_t)(m[8] | m[9] << 8) + 10;
    for (size_t i = 22; i < end;) {
      if (i + 5 > end || !m[i + 4] || i + 5 + m[i + 4] > end) {
        ++bad;
        break;
      }
      frame(context, m + i + 5, m[i + 4], (uint32_t)(m[i] | m[i + 1] << 8 | m[i + 2] << 16) | (uint32_t)m[i + 3] << 24);
      i += 5u + m[i + 4];
    }
  }
  return bad;
}

// The microphone is quiet: ten times louder, and rounded off above 0.8 instead of cut.
static inline float MicLevel(float x)
{
  const float y = x * 10.0f, a = fabsf(y);
  return a <= 0.8f ? y : copysignf(0.8f + 0.2f * tanhf((a - 0.8f) * 5.0f), y);
}

// One thread writes, the sound thread reads; samples have positions on the device's clock. The headset's own clock runs a little
// apart from it: the writer stretches the audio by up to 0.3 % to stay kMicLead ahead.
typedef struct {
  float ring[kMicRing];
  _Atomic uint64_t begin, end;   // the positions there is audio for
  double phase, drift;           // where the next sample lies between `last` and the input; mean distance from the lead
  float last;
  unsigned restarts;
} MicTimeline;

static inline void MicTimelineReset(MicTimeline *t)
{
  atomic_store_explicit(&t->end, 0, memory_order_release);
  atomic_store_explicit(&t->begin, 0, memory_order_release);
  t->phase = t->drift = 0;
  t->last = 0;
  t->restarts = 0;
}

static inline void MicTimelineWrite(MicTimeline *t, const float *in, size_t n, uint64_t now)
{
  uint64_t end = atomic_load_explicit(&t->end, memory_order_relaxed);
  // After a gap (the headset's music stream starting or stopping holds messages back for up to 0.3 s) everything late comes at
  // once. What would add more than one more lead of delay is left out.
  if (end >= now + kMicLead * 2) return;
  if (end < now) {   // the first audio, or audio again after a gap
    end = now + kMicLead;
    atomic_store_explicit(&t->end, end, memory_order_release);
    atomic_store_explicit(&t->begin, end, memory_order_release);
    t->phase = t->drift = 0;
    t->last = 0;
    ++t->restarts;
  }
  t->drift += ((double)end - (double)(now + kMicLead) - t->drift) * 0.01;
  double step = 1.0 + t->drift / (kMicRate * 2.0);   // more than wanted: take the input faster
  if (step > 1.003) step = 1.003;
  if (step < 0.997) step = 0.997;
  for (size_t i = 0; i < n; ++i) {
    for (; t->phase < 1.0; t->phase += step) {
      t->ring[end % kMicRing] = t->last + (in[i] - t->last) * (float)t->phase;
      ++end;
    }
    t->phase -= 1.0;
    t->last = in[i];
  }
  const uint64_t begin = atomic_load_explicit(&t->begin, memory_order_relaxed);
  if (end - begin > kMicRing / 2) atomic_store_explicit(&t->begin, end - kMicRing / 2, memory_order_release);
  atomic_store_explicit(&t->end, end, memory_order_release);
}

// Silence where there is no audio. The same positions may be read again.
static inline void MicTimelineRead(MicTimeline *t, uint64_t from, float *out, size_t n)
{
  const uint64_t end = atomic_load_explicit(&t->end, memory_order_acquire);
  const uint64_t begin = atomic_load_explicit(&t->begin, memory_order_acquire);
  for (size_t i = 0; i < n; ++i) {
    const uint64_t at = from + i;
    out[i] = at >= begin && at < end ? t->ring[at % kMicRing] : 0.0f;
  }
}
