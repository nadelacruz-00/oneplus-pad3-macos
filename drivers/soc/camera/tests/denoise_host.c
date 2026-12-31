// SPDX-License-Identifier: BSD-2-Clause-Patent
// The same 420v frames through the denoiser on any CPU: the pictures and the history it keeps must be those of the scalar filter, bit
// for bit. Prints what each frame costs one thread, without the making and checking of it, to compare revisions on the tablet.
#include "ErhaiCameraIsp.h"
#include <stdio.h>
#include <time.h>

static double milliseconds(void)
{
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6;
}

static uint32_t digest(uint32_t w, uint32_t h)
{
  const size_t y = (size_t)w * h, bytes = y + y / 2;
  uint8_t *input = (uint8_t *)calloc(3, bytes);
  if (!input) abort();
  uint8_t *history = input + bytes, *out = history + bytes;
  // What erhaiIspRender sets at noiseLevel 128, an eightfold gain.
  ErhaiIspDenoiseJob job = {
      input, input + y, history, history + y, out, out + y, w, w, w, h,
      15, 23, 28, 26, 8, 34, 14, 15, 64, 72, 910, 1024, 0, 1,
  };
  uint32_t seed = 1, sum = 2166136261u;
  for (unsigned i = 0; i < 6; ++i) {
    for (size_t j = 0; j < bytes; ++j) {
      seed = seed * 1664525u + 1013904223u;
      input[j] = (uint8_t)(17 * (j / w) + (j % w) / 4 + (seed >> 24) % 29 + i);
    }
    job.prevValid = i != 0;
    const double start = milliseconds();
    erhaiIspDenoiseBlocks(&job, 0, h / 2);
    printf("%ux%u frame %u: %.2f ms\n", w, h, i, milliseconds() - start);
    for (size_t j = 0; j < 2 * bytes; ++j)
      sum = (sum ^ history[j]) * 16777619u;
  }
  free(input);
  return sum;
}

int main(void)
{
  const uint32_t uneven = digest(644, 482), full = digest(1920, 1080);   // a width and height no block of eight divides
  printf("digests %08x %08x\n", uneven, full);
  return uneven == 0x2d4837b5u && full == 0x5e7fdb61u ? 0 : 1;
}
