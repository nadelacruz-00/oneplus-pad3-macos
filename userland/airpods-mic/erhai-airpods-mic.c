// SPDX-License-Identifier: BSD-2-Clause-Patent
// erhai-airpods-mic: the AirPods microphone's agent, and the microphone without the sound plug-in. All but the agent and isolation
// need root.
//   restore           the agent (Restore.h): sound back in both ears after a recording
//   isolation [on|off]  Voice Isolation of the input "AirPods HD Mic": its state, or a new one
//   status            the driver's state
//   record S FILE     S seconds (1..60) to a new WAV file that only its owner can read
//   try HEX           LAB: one microphone message, its body from the opcode on (58 00 ...)
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include "MicSource.h"
#include "Restore.h"

typedef struct { MicDecoder decoder; float *samples; size_t have, room; unsigned frames, gaps; uint32_t last; } Take;

static void frame(void *context, const uint8_t *data, uint32_t bytes, uint32_t counter)
{
  Take *t = context;
  if (t->frames++ && counter - t->last != 180) ++t->gaps;
  t->last = counter;
  if (t->have + kMicFrameSamples <= t->room) {
    const size_t n = MicDecode(&t->decoder, data, bytes, t->samples + t->have);
    for (size_t i = t->have; i < t->have + n; ++i) t->samples[i] = MicLevel(t->samples[i]);
    t->have += n;
  }
}

static void print(io_connect_t c)
{
  uint64_t s[kMicStatusCount] = {0};
  if (!MicStatus(c, s)) return;
  static const char *const state[] = {"off", "starting", "on"};
  printf("channel %s, microphone %s, starts %llu, messages %llu, dropped %llu, longest gap %llu ms, troubles %llu, last answer %06llx\n",
         s[kMicChannel] ? "open" : "closed", state[s[kMicState] % 3], s[kMicStarts], s[kMicMessages], s[kMicDropped],
         s[kMicLongestGapUs] / 1000, s[kMicTrouble], s[kMicLastAnswer]);
}

static int save(int fd, const float *s, size_t n)
{
  uint8_t h[44] = "RIFF\0\0\0\0WAVEfmt \x10\0\0\0\1\0\1\0";
  const uint32_t data = (uint32_t)n * 2, riff = data + 36, rate = kMicRate, byteRate = rate * 2;
  memcpy(h + 4, &riff, 4); memcpy(h + 24, &rate, 4); memcpy(h + 28, &byteRate, 4);
  h[32] = 2; h[34] = 16; memcpy(h + 36, "data", 4); memcpy(h + 40, &data, 4);
  FILE *f = fdopen(fd, "wb");
  if (!f) return 1;
  fwrite(h, 1, sizeof h, f);
  for (size_t i = 0; i < n; ++i) {
    const int16_t w = (int16_t)(s[i] * 32767);
    fwrite(&w, 2, 1, f);
  }
  return fclose(f) != 0;
}

// The setting is the plug-in's: it is there without a headset too.
static int isolation(const char *to)
{
  const CFStringRef bundle = CFSTR(kMicBundleID);
  AudioObjectPropertyAddress a = {kAudioHardwarePropertyTranslateBundleIDToPlugIn, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
  AudioObjectID plugIn = kAudioObjectUnknown;
  UInt32 size = sizeof plugIn;
  OSStatus rc = AudioObjectGetPropertyData(kAudioObjectSystemObject, &a, sizeof bundle, &bundle, &size, &plugIn);
  if (rc || plugIn == kAudioObjectUnknown) {
    fprintf(stderr, "the sound plug-in is not loaded\n");
    return 1;
  }
  a.mSelector = kMicIsolation;
  if (to) {
    const CFBooleanRef on = !strcmp(to, "on") ? kCFBooleanTrue : kCFBooleanFalse;
    if ((rc = AudioObjectSetPropertyData(plugIn, &a, 0, NULL, sizeof on, &on))) {
      fprintf(stderr, "cannot set it: %d\n", (int)rc);
      return 1;
    }
    sleep(3);   // the plug-in looks once a second, and the first time it loads the effect
  }
  CFTypeRef on = NULL, delay = NULL;
  size = sizeof on;
  if ((rc = AudioObjectGetPropertyData(plugIn, &a, 0, NULL, &size, &on)) || !on) {
    fprintf(stderr, "this plug-in has no Voice Isolation: %d\n", (int)rc);
    return 1;
  }
  a.mSelector = kMicIsolationDelay;
  size = sizeof delay;
  int samples = 0;
  if (!AudioObjectGetPropertyData(plugIn, &a, 0, NULL, &size, &delay) && delay) CFNumberGetValue(delay, kCFNumberIntType, &samples);
  if (!CFEqual(on, kCFBooleanTrue)) printf("Voice Isolation: off\n");
  else if (samples) printf("Voice Isolation: on, %.0f ms of delay\n", samples * 1000.0 / kMicRate);
  else printf("Voice Isolation: on, but not in use (see the log: airpods-mic)\n");
  return CFEqual(on, kCFBooleanTrue) && !samples;
}

int main(int argc, char **argv)
{
  const char *what = argc > 1 ? argv[1] : "";
  const int seconds = argc == 4 ? atoi(argv[2]) : 0;
  if (argc == 2 && !strcmp(what, "restore")) return restoreAgent();
  if (!strcmp(what, "isolation") && (argc == 2 || (argc == 3 && (!strcmp(argv[2], "on") || !strcmp(argv[2], "off")))))
    return isolation(argc == 3 ? argv[2] : NULL);
  const bool record = !strcmp(what, "record") && seconds >= 1 && seconds <= 60;
  if (!record && !(argc == 2 && !strcmp(what, "status")) && !(argc == 3 && !strcmp(what, "try"))) {
    fprintf(stderr, "usage: erhai-airpods-mic restore | isolation [on|off] | status | record SECONDS FILE.wav | try HEX\n");
    return 2;
  }
  kern_return_t rc;
  const io_connect_t c = MicOpen(&rc);
  if (!c) {
    fprintf(stderr, "the driver's microphone service: %s\n", rc == kIOReturnNoDevice ? "not there" : rc == kIOReturnNotPrivileged ? "root only" : "cannot be opened");
    return 1;
  }
  if (!strcmp(what, "try")) {
    uint8_t body[64];
    size_t n = 0;
    for (const char *p = argv[2]; p[0] && p[1] && n < sizeof body; p += 2) {
      const char two[3] = {p[0], p[1], 0};
      body[n++] = (uint8_t)strtoul(two, NULL, 16);
    }
    rc = IOConnectCallStructMethod(c, 3, body, n, NULL, NULL);
    printf("sent %zu bytes: %#x\n", n, rc);
    return rc != 0;
  }
  if (!record) {
    print(c);
    return 0;
  }
  const int fd = open(argv[3], O_WRONLY | O_CREAT | O_EXCL, 0600);
  Take t = {.room = (size_t)(seconds + 5) * kMicRate};
  t.samples = calloc(t.room, sizeof(float));
  OSStatus opened;
  if (fd < 0 || !t.samples || (opened = MicDecoderOpen(&t.decoder))) {
    fprintf(stderr, "cannot make the file or the decoder\n");
    return 1;
  }
  if ((rc = MicRecord(c, true))) {
    fprintf(stderr, "cannot record: %#x%s\n", rc, rc == kIOReturnExclusiveAccess ? " (another program is recording)" : "");
    return 1;
  }
  unsigned bad = 0;
  uint8_t buffer[4096];
  const uint64_t end = clock_gettime_nsec_np(CLOCK_UPTIME_RAW) + (uint64_t)seconds * NSEC_PER_SEC;
  for (int i = 0; clock_gettime_nsec_np(CLOCK_UPTIME_RAW) < end; ++i) {
    usleep(20000);
    size_t n;
    while ((n = MicRead(c, buffer, sizeof buffer))) bad += MicParse(buffer, n, frame, &t);
    if (i % 100 == 99) print(c);
  }
  print(c);
  MicRecord(c, false);
  usleep(400000);
  print(c);
  double sum = 0;
  float peak = 0;
  for (size_t i = 0; i < t.have; ++i) {
    sum += (double)t.samples[i] * t.samples[i];
    if (fabsf(t.samples[i]) > peak) peak = fabsf(t.samples[i]);
  }
  printf("%u frames, %u gaps, %u bad messages, %u refused by the decoder, %.2f s, level %.1f dB, peak %.2f\n", t.frames, t.gaps, bad,
         t.decoder.refused, (double)t.have / kMicRate, t.have ? 10 * log10(sum / t.have + 1e-12) : -120.0, peak);
  MicDecoderClose(&t.decoder);
  return save(fd, t.samples, t.have);
}
