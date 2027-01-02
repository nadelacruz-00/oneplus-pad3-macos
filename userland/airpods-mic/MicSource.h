// SPDX-License-Identifier: BSD-2-Clause-Patent
// The driver's microphone service (drivers/soc/bluetooth/AapMicService.h) and the decoder, for the sound plug-in and the tool.
#pragma once
#include <AudioToolbox/AudioToolbox.h>
#include <IOKit/IOKitLib.h>
#include "MicTimeline.h"

#define kMicDeviceUID "org.erhai.airpods-mic"
#define kMicBundleID "org.erhai.airpods-mic"
// The plug-in's own properties. Voice Isolation: a CFBoolean that any program may set; its delay: a CFNumber of samples, 0 while off.
enum { kMicIsolation = 'viso', kMicIsolationDelay = 'visd' };

enum { kMicChannel, kMicState, kMicStarts, kMicMessages, kMicDropped, kMicLongestGapUs, kMicTrouble, kMicLastAnswer, kMicStatusCount };

#ifndef MIC_TEST_SOURCE   // the test has its own
static inline io_connect_t MicOpen(kern_return_t *result)
{
  io_connect_t connection = IO_OBJECT_NULL;
  const io_service_t service = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("ErhaiAapMic"));
  *result = service ? IOServiceOpen(service, mach_task_self(), 0, &connection) : kIOReturnNoDevice;
  if (service) IOObjectRelease(service);
  return *result ? IO_OBJECT_NULL : connection;
}

static inline bool MicStatus(io_connect_t c, uint64_t status[kMicStatusCount])
{
  uint32_t n = kMicStatusCount;
  return c && IOConnectCallScalarMethod(c, 0, NULL, 0, status, &n) == kIOReturnSuccess && n == kMicStatusCount;
}

static inline kern_return_t MicRecord(io_connect_t c, bool on)
{
  const uint64_t value = on;
  return IOConnectCallScalarMethod(c, 1, &value, 1, NULL, NULL);
}

static inline size_t MicRead(io_connect_t c, uint8_t *out, size_t room)
{
  size_t n = room;
  return IOConnectCallStructMethod(c, 2, NULL, 0, out, &n) == kIOReturnSuccess ? n : 0;
}

#endif
typedef struct {
  AudioConverterRef converter;
  const uint8_t *data;
  uint32_t bytes;
  AudioStreamPacketDescription packet;
  unsigned refused;
} MicDecoder;

static inline OSStatus MicDecoderOpen(MicDecoder *d)
{
  const AudioStreamBasicDescription eld = {.mSampleRate = kMicRate, .mFormatID = kAudioFormatMPEG4AAC_ELD,
                                           .mFramesPerPacket = kMicFrameSamples, .mChannelsPerFrame = 1};
  const AudioStreamBasicDescription pcm = {.mSampleRate = kMicRate, .mFormatID = kAudioFormatLinearPCM,
                                           .mFormatFlags = kAudioFormatFlagsNativeFloatPacked, .mBytesPerPacket = 4,
                                           .mFramesPerPacket = 1, .mBytesPerFrame = 4, .mChannelsPerFrame = 1, .mBitsPerChannel = 32};
  memset(d, 0, sizeof *d);
  return AudioConverterNew(&eld, &pcm, &d->converter);
}

static inline void MicDecoderClose(MicDecoder *d)
{
  if (d->converter) AudioConverterDispose(d->converter);
  d->converter = NULL;
}

enum { kMicNoMore = 'none' };
static inline OSStatus MicDecoderInput(AudioConverterRef c, UInt32 *packets, AudioBufferList *io, AudioStreamPacketDescription **packet,
                                       void *user)
{
  (void)c;
  MicDecoder *d = user;
  if (!d->bytes) {
    *packets = 0;
    return kMicNoMore;
  }
  io->mBuffers[0] = (AudioBuffer){1, d->bytes, (void *)d->data};
  d->packet = (AudioStreamPacketDescription){0, 0, d->bytes};
  if (packet) *packet = &d->packet;
  d->bytes = 0;
  *packets = 1;
  return noErr;
}

// One frame to at most kMicFrameSamples samples, as quiet as the headset sends them (MicLevel). The converter's delay stays inside it.
static inline size_t MicDecode(MicDecoder *d, const uint8_t *data, uint32_t bytes, float out[kMicFrameSamples])
{
  d->data = data;
  d->bytes = bytes;
  UInt32 n = kMicFrameSamples;
  AudioBufferList list = {1, {{1, kMicFrameSamples * sizeof(float), out}}};
  const OSStatus rc = AudioConverterFillComplexBuffer(d->converter, MicDecoderInput, d, &n, &list, NULL);
  if (rc && rc != kMicNoMore) {
    ++d->refused;
    AudioConverterReset(d->converter);
    return 0;
  }
  return n;
}
