// SPDX-License-Identifier: BSD-2-Clause-Patent
// macOS's Voice Isolation (the effect AUSoundIsolation) on the microphone's samples: one channel at kMicRate, any count up to
// kIsolationMost at a time. What comes out is `delay` samples late.
#pragma once
#include <AudioToolbox/AudioToolbox.h>
#include <math.h>
#include <string.h>
#include "MicTimeline.h"

enum { kIsolationMost = 4 * kMicFrameSamples };
typedef struct { AudioUnit unit; float in[kIsolationMost]; UInt32 ready, delay; Float64 at; } Isolation;

static inline OSStatus IsolationInput(void *user, AudioUnitRenderActionFlags *flags, const AudioTimeStamp *time, UInt32 bus, UInt32 n,
                                      AudioBufferList *io)
{
  (void)flags; (void)time; (void)bus;
  Isolation *i = user;
  if (n != i->ready || io->mNumberBuffers != 1) return kAudioUnitErr_TooManyFramesToProcess;
  io->mBuffers[0] = (AudioBuffer){1, n * (UInt32)sizeof(float), i->in};
  i->ready = 0;
  return noErr;
}

static inline void IsolationClose(Isolation *i)
{
  if (i->unit) AudioComponentInstanceDispose(i->unit);   // it uninitializes the unit too
  i->unit = NULL;
}

// Takes about 0.1 s.
static inline OSStatus IsolationOpen(Isolation *i)
{
  memset(i, 0, sizeof *i);
  const AudioComponentDescription what = {kAudioUnitType_Effect, kAudioUnitSubType_AUSoundIsolation, kAudioUnitManufacturer_Apple, 0, 0};
  const AudioComponent found = AudioComponentFindNext(NULL, &what);
  if (!found) return kAudioComponentErr_InstanceInvalidated;
  OSStatus rc = AudioComponentInstanceNew(found, &i->unit);
  if (rc) return rc;
  const AudioStreamBasicDescription pcm = {.mSampleRate = kMicRate, .mFormatID = kAudioFormatLinearPCM,
                                           .mFormatFlags = kAudioFormatFlagsNativeFloatPacked | kAudioFormatFlagIsNonInterleaved,
                                           .mBytesPerPacket = 4, .mFramesPerPacket = 1, .mBytesPerFrame = 4, .mChannelsPerFrame = 1,
                                           .mBitsPerChannel = 32};
  const AURenderCallbackStruct input = {IsolationInput, i};
  const UInt32 most = kIsolationMost;
  Float64 seconds = 0;
  UInt32 size = sizeof seconds;
  if (!(rc = AudioUnitSetProperty(i->unit, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0, &pcm, sizeof pcm)) &&
      !(rc = AudioUnitSetProperty(i->unit, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Output, 0, &pcm, sizeof pcm)) &&
      !(rc = AudioUnitSetProperty(i->unit, kAudioUnitProperty_MaximumFramesPerSlice, kAudioUnitScope_Global, 0, &most, sizeof most)) &&
      !(rc = AudioUnitSetProperty(i->unit, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, &input, sizeof input)) &&
      !(rc = AudioUnitSetParameter(i->unit, kAUSoundIsolationParam_WetDryMixPercent, kAudioUnitScope_Global, 0, 100, 0)) &&
      !(rc = AudioUnitSetParameter(i->unit, kAUSoundIsolationParam_SoundToIsolate, kAudioUnitScope_Global, 0,
                                   kAUSoundIsolationSoundType_Voice, 0)) &&
      !(rc = AudioUnitInitialize(i->unit)))
    rc = AudioUnitGetProperty(i->unit, kAudioUnitProperty_Latency, kAudioUnitScope_Global, 0, &seconds, &size);
  if (!rc && !(seconds > 0 && seconds < 0.5)) rc = kAudioUnitErr_InvalidPropertyValue;
  if (rc) IsolationClose(i);
  i->delay = (UInt32)lround(seconds * kMicRate);
  return rc;
}

// In place. After an error the samples are as they were.
static inline OSStatus IsolationRun(Isolation *i, float *samples, size_t n)
{
  if (!n) return noErr;
  if (!i->unit || n > kIsolationMost) return kAudioUnitErr_TooManyFramesToProcess;
  float out[kIsolationMost];
  memcpy(i->in, samples, n * sizeof *samples);
  i->ready = (UInt32)n;
  AudioBufferList list = {1, {{1, (UInt32)(n * sizeof(float)), out}}};
  AudioUnitRenderActionFlags flags = 0;
  const AudioTimeStamp time = {.mSampleTime = i->at, .mFlags = kAudioTimeStampSampleTimeValid};
  const OSStatus rc = AudioUnitRender(i->unit, &flags, &time, 0, (UInt32)n, &list);
  if (rc) return rc;
  i->at += (Float64)n;
  memcpy(samples, list.mBuffers[0].mData, n * sizeof *samples);
  return noErr;
}

// The delay in samples, or 0 when this process cannot use the effect.
static inline UInt32 IsolationProbe(OSStatus *rc)
{
  static Isolation probe;
  float samples[kIsolationMost] = {0};
  *rc = IsolationOpen(&probe);
  for (int k = 0; !*rc && k < 4; ++k) *rc = IsolationRun(&probe, samples, kIsolationMost);
  const UInt32 delay = *rc ? 0 : probe.delay;
  IsolationClose(&probe);
  return delay;
}
