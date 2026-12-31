// SPDX-License-Identifier: BSD-2-Clause-Patent
// MicTimeline.h: message parsing, and audio of a headset whose clock runs apart from the device's, arriving in bursts.
#include <stdio.h>
#include <stdlib.h>
#include "../MicTimeline.h"

#define CHECK(x) do { if (!(x)) { printf("%s:%d: %s\n", __FILE__, __LINE__, #x); exit(1); } } while (0)

typedef struct { unsigned frames, bytes; uint32_t counter; } Seen;
static void seen(void *c, const uint8_t *data, uint32_t bytes, uint32_t counter)
{
  Seen *s = c;
  ++s->frames;
  s->bytes += bytes;
  s->counter = counter;
  CHECK(data[0] == 0x88 && data[bytes - 1] == 0x88);
}

static volatile uint8_t sink;
static void touched(void *c, const uint8_t *data, uint32_t bytes, uint32_t counter)
{
  (void)c; (void)counter;
  for (uint32_t i = 0; i < bytes; ++i) sink = data[i];
}

static size_t message(uint8_t *b, uint32_t counter)
{
  size_t n = 24;
  for (unsigned f = 0; f < 4; ++f, counter += 180) {
    const uint8_t bytes = (uint8_t)(70 + f);
    memcpy(b + n, &counter, 4);
    b[n + 4] = bytes;
    memset(b + n + 5, 0x88, bytes);
    n += 5u + bytes;
  }
  const uint8_t head[24] = {(uint8_t)(n - 2), (uint8_t)((n - 2) >> 8), 4, 0, 4, 0, 0x58, 0, 1, 0, (uint8_t)(n - 12), (uint8_t)((n - 12) >> 8),
                            0x58, 0, 1, 0, (uint8_t)(n - 18), (uint8_t)((n - 18) >> 8), 0x18, 0x4b};
  memcpy(b, head, sizeof head);
  return n;
}

static void parse(void)
{
  uint8_t b[2048];
  size_t n = message(b, 0x80000000u);
  n += message(b + n, 0x80000000u + 720);
  Seen s = {0};
  CHECK(MicParse(b, n, seen, &s) == 0 && s.frames == 8 && s.bytes == 2 * (70 + 71 + 72 + 73) && s.counter == 0x80000000u + 7 * 180);
  for (size_t cut = 0; cut < n; ++cut) {   // never past the end (address sanitizer)
    uint8_t *c = malloc(cut ? cut : 1);
    memcpy(c, b, cut);
    (void)MicParse(c, cut, touched, NULL);
    free(c);
  }
  srand(1);
  for (unsigned i = 0; i < 20000; ++i) {   // damage, mostly in the lengths
    uint8_t *c = malloc(n);
    memcpy(c, b, n);
    c[rand() % 30] = (uint8_t)rand();
    c[(size_t)rand() % n] = (uint8_t)rand();
    (void)MicParse(c, n, touched, NULL);
    free(c);
  }
}

static void level(void)
{
  float before = -1.0f;
  for (float x = -1; x <= 1; x += 0.001f) {
    const float y = MicLevel(x);
    CHECK(y >= before && fabsf(y) <= 1.0f);
    before = y;
  }
  CHECK(MicLevel(0.05f) == 0.5f && MicLevel(0) == 0);
}

static MicTimeline t;

// `rate`: the headset's clock against the device's. Messages of 1440 samples; now and then one waits up to 100 ms.
static void drift(double rate)
{
  MicTimelineReset(&t);
  float in[1440], out[480];
  double sent = 0;
  uint64_t made = 0, read = 0;
  float last = 0, steepest = 0;
  unsigned silent = 0;
  srand(2);
  for (uint64_t now = 0, hold = 0; now < 120ull * kMicRate; now += 480) {
    sent += 480 * rate;
    if (now >= hold)
      for (; made + 1440 <= sent; made += 1440) {
        for (unsigned i = 0; i < 1440; ++i) in[i] = 0.5f * (float)sin((double)(made + i) * 440 * 2 * 3.14159265358979 / kMicRate);
        MicTimelineWrite(&t, in, 1440, now);
        if (rand() % 40 == 0) hold = now + 4800;
      }
    for (; read + 480 <= now; read += 480) {
      MicTimelineRead(&t, read, out, 480);
      if (read < kMicLead + 4800) {
        last = out[479];
        continue;
      }
      for (unsigned i = 0; i < 480; ++i) {
        if (fabsf(out[i] - last) > steepest) steepest = fabsf(out[i] - last);
        silent += out[i] == 0 && last == 0;
        last = out[i];
      }
    }
  }
  const double ahead = (double)atomic_load(&t.end) - 120.0 * kMicRate;
  printf("clock %+.0f ppm: %u restarts, %u silent, steepest %.4f, ahead %.0f of %d\n", (rate - 1) * 1e6, t.restarts, silent, steepest, ahead, kMicLead);
  CHECK(t.restarts == 1 && silent == 0 && steepest < 0.031f);   // 440 Hz at 0.5: 0.0288
  CHECK(ahead > kMicLead - 6500 && ahead < kMicLead + 3500);
}

static void gap(void)
{
  MicTimelineReset(&t);
  float in[1440], out[480];
  for (unsigned i = 0; i < 1440; ++i) in[i] = 0.5f;
  MicTimelineRead(&t, 0, out, 480);
  CHECK(out[0] == 0 && out[479] == 0);
  MicTimelineWrite(&t, in, 1440, 1000);
  MicTimelineRead(&t, 1000 + kMicLead - 240, out, 480);
  CHECK(out[239] == 0 && out[300] == 0.5f);
  MicTimelineRead(&t, 1000 + kMicLead - 240, out, 480);   // the same again
  CHECK(out[239] == 0 && out[300] == 0.5f);
  MicTimelineRead(&t, 1000 + kMicLead + 1440, out, 480);
  CHECK(out[100] == 0);
  MicTimelineWrite(&t, in, 1440, 200000);                 // audio again after a loss
  CHECK(t.restarts == 2);
  MicTimelineRead(&t, 1000 + kMicLead, out, 480);
  CHECK(out[10] == 0);
}

// Nothing for 0.32 s, then all of it at once: sound again at once, and no long delay after it.
static void late(void)
{
  MicTimelineReset(&t);
  float in[1440], out[480];
  for (unsigned i = 0; i < 1440; ++i) in[i] = 0.5f;
  uint64_t now = 0, made = 0;
  unsigned silent = 0;
  for (; now < 20ull * kMicRate; now += 480) {
    const bool held = now >= 240000 && now < 240000 + 15360;
    if (!held) for (; made + 1440 <= now; made += 1440) MicTimelineWrite(&t, in, 1440, now);
    MicTimelineRead(&t, now, out, 480);
    if (now > 48000) for (unsigned i = 0; i < 480; ++i) silent += out[i] == 0;
    if (now == 260000 / 480 * 480) CHECK(atomic_load(&t.end) < now + kMicLead * 2 + 1440);
  }
  printf("late: %u ms silent, %u restarts, ahead %.0f of %d\n", silent / 48, t.restarts, (double)atomic_load(&t.end) - (double)now, kMicLead);
  CHECK(t.restarts == 2 && silent < 48 * 400);
  CHECK(atomic_load(&t.end) < now + kMicLead * 2);
}

int main(void)
{
  parse();
  level();
  gap();
  drift(1.0);
  drift(1.0002);
  drift(0.9998);
  drift(1.001);
  late();
  puts("timeline: ok");
}
