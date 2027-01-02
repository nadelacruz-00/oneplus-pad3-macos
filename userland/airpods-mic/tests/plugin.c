// SPDX-License-Identifier: BSD-2-Clause-Patent
// The whole plug-in on macOS with a stand-in for the driver and for coreaudiod: noisy speech as AAC-ELD messages in real time, and
// what a program then reads, with Voice Isolation on, off, and failing. Argument: speech, a mono 16-bit WAV at 48 kHz.
#include <stdio.h>
#include <stdlib.h>
#include <AudioToolbox/AudioToolbox.h>
#include <IOKit/IOKitLib.h>
#define MIC_TEST_SOURCE
#include "../MicSource.h"
static io_connect_t MicOpen(kern_return_t *rc) { *rc = 0; return 1; }
static _Bool MicStatus(io_connect_t c, uint64_t s[kMicStatusCount]) { (void)c; s[kMicChannel] = 1; return 1; }
static kern_return_t MicRecord(io_connect_t c, _Bool on);
static size_t MicRead(io_connect_t c, uint8_t *out, size_t room);
#include "../AirPodsMicPlugIn.c"

#define CHECK(x) do { if (!(x)) { printf("%s:%d: %s\n", __FILE__, __LINE__, #x); exit(1); } } while (0)
enum { kSeconds = 7, kAll = kSeconds * kMicRate, kQuiet = kMicRate };   // noise alone for the first second
static float gSound[kAll + 4 * kMicFrameSamples];
typedef struct { uint8_t data[250]; uint32_t bytes; } Packet;
static Packet gPackets[kAll / kMicFrameSamples + 8];
static unsigned gPacketCount, gNext, gStarts, gStops;
static uint64_t gFrom;

static OSStatus give(AudioConverterRef c, UInt32 *n, AudioBufferList *io, AudioStreamPacketDescription **d, void *user)
{
  (void)c; (void)d;
  size_t *at = user;
  if (*at + *n > kAll) *n = (UInt32)(kAll - *at);
  io->mBuffers[0] = (AudioBuffer){1, *n * 4, gSound + *at};
  *at += *n;
  return noErr;
}
static void encode(void)
{
  AudioStreamBasicDescription eld = {.mSampleRate = kMicRate, .mFormatID = kAudioFormatMPEG4AAC_ELD, .mFramesPerPacket = kMicFrameSamples, .mChannelsPerFrame = 1};
  const AudioStreamBasicDescription pcm = format();
  AudioConverterRef c;
  const OSStatus rc = AudioConverterNew(&pcm, &eld, &c);
  if (rc) { printf("encoder: %d\n", (int)rc); exit(1); }
  UInt32 rate = 64000;
  AudioConverterSetProperty(c, kAudioConverterEncodeBitRate, sizeof rate, &rate);
  for (size_t at = 0; at < kAll;) {
    Packet *p = gPackets + gPacketCount;
    UInt32 one = 1;
    AudioBufferList l = {1, {{1, sizeof p->data, p->data}}};
    AudioStreamPacketDescription d;
    CHECK(!AudioConverterFillComplexBuffer(c, give, &at, &one, &l, &d));
    if (!one) break;
    CHECK(d.mDataByteSize && d.mDataByteSize < 250);
    p->bytes = d.mDataByteSize;
    ++gPacketCount;
  }
  AudioConverterDispose(c);
}

static kern_return_t MicRecord(io_connect_t c, _Bool on)
{
  (void)c;
  ++*(on ? &gStarts : &gStops);
  gNext = 0;
  gFrom = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
  return 0;
}
static size_t MicRead(io_connect_t c, uint8_t *out, size_t room)   // one message of four frames every 30 ms
{
  (void)c; (void)room;
  const uint64_t due = (clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - gFrom) / 30000000;
  if (gNext / 4 >= due || gNext + 4 > gPacketCount) return 0;
  size_t n = 24;
  for (unsigned k = 0; k < 4; ++k, ++gNext) {
    const uint32_t counter = gNext * 180;
    memcpy(out + n, &counter, 4);
    out[n + 4] = (uint8_t)gPackets[gNext].bytes;
    memcpy(out + n + 5, gPackets[gNext].data, gPackets[gNext].bytes);
    n += 5 + gPackets[gNext].bytes;
  }
  const uint8_t head[24] = {(uint8_t)(n - 2), (uint8_t)((n - 2) >> 8), 4, 0, 4, 0, 0x58, 0, 1, 0, (uint8_t)(n - 12), (uint8_t)((n - 12) >> 8),
                            0x58, 0, 1, 0, (uint8_t)(n - 18), (uint8_t)((n - 18) >> 8), 0x18, 0x4b};
  memcpy(out, head, sizeof head);
  return n;
}

// coreaudiod
static _Atomic int gKept = -1, gChanges;
static OSStatus hostChanged(AudioServerPlugInHostRef h, AudioObjectID o, UInt32 n, const AudioObjectPropertyAddress *p) { (void)h; (void)o; (void)n; (void)p; return 0; }
static OSStatus hostCopy(AudioServerPlugInHostRef h, CFStringRef k, CFPropertyListRef *v) { (void)h; (void)k; *v = NULL; return kAudioHardwareUnknownPropertyError; }
static OSStatus hostWrite(AudioServerPlugInHostRef h, CFStringRef k, CFPropertyListRef v) { (void)h; (void)k; gKept = CFBooleanGetValue(v); return 0; }
static OSStatus hostDelete(AudioServerPlugInHostRef h, CFStringRef k) { (void)h; (void)k; return 0; }
static AudioServerPlugInDriverRef gDriver;
static OSStatus hostRequest(AudioServerPlugInHostRef h, AudioObjectID o, UInt64 action, void *info)
{
  (void)h;
  ++gChanges;
  return (*gDriver)->PerformDeviceConfigurationChange(gDriver, o, action, info);
}
static const AudioServerPlugInHostInterface gTestHost = {hostChanged, hostCopy, hostWrite, hostDelete, hostRequest};

static UInt32 latency(void)
{
  const AudioObjectPropertyAddress a = {kAudioDevicePropertyLatency, kAudioObjectPropertyScopeInput, 0};
  UInt32 v = 0, size = sizeof v;
  CHECK(!(*gDriver)->GetPropertyData(gDriver, kDevice, 0, &a, 0, NULL, sizeof v, &size, &v) && size == sizeof v);
  return v;
}
static void set(bool on)
{
  const AudioObjectPropertyAddress a = {kMicIsolation, kAudioObjectPropertyScopeGlobal, 0};
  const CFTypeRef v = on ? kCFBooleanTrue : kCFBooleanFalse, wrong = CFSTR("on");
  Boolean settable = false;
  CHECK(!(*gDriver)->IsPropertySettable(gDriver, kAudioObjectPlugInObject, 0, &a, &settable) && settable);
  CHECK((*gDriver)->SetPropertyData(gDriver, kAudioObjectPlugInObject, 0, &a, 0, NULL, sizeof wrong, &wrong));
  CHECK(!(*gDriver)->SetPropertyData(gDriver, kAudioObjectPlugInObject, 0, &a, 0, NULL, sizeof v, &v) && gKept == on);
  CFTypeRef now = NULL;
  UInt32 size;
  CHECK(!(*gDriver)->GetPropertyData(gDriver, kAudioObjectPlugInObject, 0, &a, 0, NULL, sizeof now, &size, &now) && now == v);
  sleep(2);
}

static double db(const float *s, size_t n) { double e = 1e-20; for (size_t i = 0; i < n; ++i) e += (double)s[i] * s[i]; return 10 * log10(e / (double)n); }

// Reads as a program does, and finds how late the speech is. `broken`: the effect fails half way.
static double take(const char *what, bool isolated, bool broken)
{
  static float got[kAll];
  const unsigned starts = gStarts;
  CHECK(!(*gDriver)->StartIO(gDriver, kDevice, 0));
  for (size_t at = 0; at < kAll; at += 480) {
    while (samplesNow() < at + 960) usleep(1000);
    if (broken && at == kAll / 2 / 480 * 480) atomic_store(&gIsolationBroken, true);
    AudioServerPlugInIOCycleInfo cycle = {0};
    cycle.mInputTime.mSampleTime = (Float64)at;
    CHECK(!(*gDriver)->DoIOOperation(gDriver, kDevice, kStream, 0, kAudioServerPlugInIOOperationReadInput, 480, &cycle, got + at, NULL));
  }
  CHECK(!(*gDriver)->StopIO(gDriver, kDevice, 0));
  CHECK(gStarts == starts + 1);
  // The timeline stretches the sound a little, so short pieces are matched: each gives its delay, and the best ones count.
  enum { kPiece = kMicRate / 20, kPieces = 40 };
  const size_t from = kQuiet + kMicRate / 2, n = 2 * kMicRate;
  double match = 0, late = 0;
  unsigned good = 0, loud = 0;
  for (unsigned k = 0; k < kPieces; ++k) {
    const float *x = gSound + from + k * kPiece;
    if (db(x, kPiece) < db(gSound + from, n) - 3) continue;
    ++loud;
    double best = 0, at = 0, xx = 1e-20;
    for (size_t i = 0; i < kPiece; ++i) xx += (double)x[i] * x[i];
    for (size_t lag = kMicRate / 10; lag < kMicRate * 3 / 10; ++lag) {
      const float *y = got + from + k * kPiece + lag;
      double xy = 0, yy = 1e-20;
      for (size_t i = 0; i < kPiece; i += 2) { xy += 2.0 * x[i] * y[i]; yy += 2.0 * y[i] * y[i]; }
      if (xy / sqrt(xx * yy) > best) { best = xy / sqrt(xx * yy); at = (double)lag; }
    }
    match += best;
    if (best > 0.8) { late += at; ++good; }
  }
  match /= loud;
  late /= good ? good : 1;
  const double noise = db(got + kMicRate * 6 / 10, kMicRate / 3), speech = db(got + from + (size_t)late, n);
  printf("%-22s noise %7.1f dB, speech %6.1f dB, %5.1f ms late, match %.3f, second half %6.1f dB, restarts %u\n", what, noise, speech, late / 48.0,
         match, db(got + kAll / 2 + kMicRate, 2 * kMicRate), gTimeline.restarts);
  CHECK(match > 0.8 && good * 2 > loud && speech > -30 && gTimeline.restarts == 1);
  CHECK(isolated ? noise < -60 : noise > -45);
  CHECK(db(got + kAll / 2 + kMicRate, 2 * kMicRate) > -35);   // the sound goes on, with the effect or without
  sleep(3);                                                    // past kLinger
  CHECK(gStops == gStarts);
  return late;
}

int main(int argc, char **argv)
{
  CHECK(argc == 2);
  FILE *f = fopen(argv[1], "rb");
  CHECK(f && !fseek(f, 44, SEEK_SET));
  static int16_t speech[kAll - kQuiet];
  const size_t n = fread(speech, 2, kAll - kQuiet, f);
  CHECK(n > 4 * kMicRate);
  srand(1);
  for (size_t i = 0; i < kAll; ++i)   // as quiet as the headset: MicLevel makes it ten times louder
    gSound[i] = 0.1f * ((i >= kQuiet ? (float)speech[(i - kQuiet) % n] / 32768 : 0) + 0.04f * ((float)rand() / (float)RAND_MAX - 0.5f));
  encode();
  gDriver = AirPodsMicCreate(NULL, kAudioServerPlugInTypeUUID);
  CHECK(gDriver && !(*gDriver)->Initialize(gDriver, &gTestHost));
  sleep(2);
  CHECK(latency() > kMicLead + 1000 && atomic_load(&gPresent));
  const UInt32 with = latency();
  const double on = take("isolation on", true, false);
  set(false);
  CHECK(latency() == kMicLead);
  const double off = take("isolation off", false, false);
  printf("the effect adds %.1f ms, and the latency says %.1f ms\n", (on - off) / 48, (with - kMicLead) / 48.0);
  CHECK(fabs(on - off - (with - kMicLead)) < kMicRate * 15 / 1000);
  set(true);
  CHECK(latency() == with);
  take("it fails half way", true, true);
  CHECK(latency() == kMicLead);
  printf("ok: latency %u samples with, %u without, %d changes\n", with, kMicLead, gChanges);
  return 0;
}
