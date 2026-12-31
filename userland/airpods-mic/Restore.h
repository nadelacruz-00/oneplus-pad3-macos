// SPDX-License-Identifier: BSD-2-Clause-Patent
// After the AirPods microphone stops, music often comes from one ear only until the headset's music stream starts anew. This agent
// starts it anew: it moves the sound to the built-in speaker for a moment and back, which suspends the stream. It runs in the
// user's session. (macOS does not take a virtual, hidden device as the output, though setting it gives no error.)
//
// macOS also makes the headset's own input the default each time it connects. That one goes over a voice link, which ends the music
// and does not work on every tablet; the agent puts this microphone in its place, unless the user chooses the other one later.
#pragma once
#include <CoreAudio/CoreAudio.h>
#include <dispatch/dispatch.h>
#include <os/log.h>
#include <signal.h>
#include <time.h>
#include "MicSource.h"

enum { kChosenBySystemMs = 10000,   // after the microphone's device appears; macOS has taken 1.5 s
        kAwayMs = 100,   // the stream is suspended within 20 ms, and 50 ms have worked
        kAfterStopMs = 3000 };   // the plug-in keeps the microphone 2 s after the last program's stop

static AudioObjectID sMic;           // the microphone's device, 0 while there is none
static bool sRecording, sAway;
static uint64_t sAppeared;          // when the device came
static unsigned sTurn;               // a new recording cancels what an older stop has planned

#define AGENT(...) os_log(OS_LOG_DEFAULT, "airpods-mic restore: " __VA_ARGS__)

static UInt32 readNumber(AudioObjectID object, AudioObjectPropertySelector selector)
{
  const AudioObjectPropertyAddress at = {selector, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
  UInt32 v = 0, n = sizeof v;
  return AudioObjectGetPropertyData(object, &at, 0, NULL, &n, &v) ? 0 : v;
}
static AudioObjectID deviceWithUID(CFStringRef uid)
{
  const AudioObjectPropertyAddress at = {kAudioHardwarePropertyTranslateUIDToDevice, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
  AudioObjectID v = 0;
  UInt32 n = sizeof v;
  return AudioObjectGetPropertyData(kAudioObjectSystemObject, &at, sizeof uid, &uid, &n, &v) ? 0 : v;
}
static AudioObjectID output(void) { return readNumber(kAudioObjectSystemObject, kAudioHardwarePropertyDefaultOutputDevice); }
static bool setOutput(AudioObjectID device)
{
  const AudioObjectPropertyAddress at = {kAudioHardwarePropertyDefaultOutputDevice, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
  return device && !AudioObjectSetPropertyData(kAudioObjectSystemObject, &at, 0, NULL, sizeof device, &device);
}
static AudioObjectID input(void) { return readNumber(kAudioObjectSystemObject, kAudioHardwarePropertyDefaultInputDevice); }
static bool overBluetooth(AudioObjectID device) { return readNumber(device, kAudioDevicePropertyTransportType) == kAudioDeviceTransportTypeBluetooth; }

static AudioObjectID speaker(void)
{
  const AudioObjectPropertyAddress at = {kAudioHardwarePropertyDevices, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
  AudioObjectID devices[64];
  UInt32 n = sizeof devices;
  if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &at, 0, NULL, &n, devices)) return 0;
  for (UInt32 i = 0; i < n / sizeof devices[0]; ++i) {
    const AudioObjectPropertyAddress streams = {kAudioDevicePropertyStreams, kAudioObjectPropertyScopeOutput, kAudioObjectPropertyElementMain};
    UInt32 bytes = 0;
    if (readNumber(devices[i], kAudioDevicePropertyTransportType) == kAudioDeviceTransportTypeBuiltIn &&
        !AudioObjectGetPropertyDataSize(devices[i], &streams, 0, NULL, &bytes) && bytes) return devices[i];
  }
  return 0;
}

// Back to the headset, unless the user chose another output meanwhile. A headset that is gone leaves the sound on the speaker.
static void comeBack(AudioObjectID to, AudioObjectID away, unsigned tries)
{
  const bool still = output() == away;
  if (still && tries < 25 && !(setOutput(to) && output() == to)) {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 200 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{ comeBack(to, away, tries + 1); });
    return;
  }
  AGENT("after %u more tries: %{public}s", tries, output() == to ? "sound is back" : still ? "the headset is gone" : "another output was chosen");
  sAway = false;
}

static bool playing(AudioObjectID device) { return readNumber(device, kAudioDevicePropertyDeviceIsRunningSomewhere) != 0; }

// `to`: the output the music played on when the recording ended. If it is paused by now, the next play would still be in one ear:
// that is waited for. A recording that ended without music needs nothing.
static void startAnew(AudioObjectID to, unsigned turn)
{
  const AudioObjectID away = speaker();
  if (turn != sTurn || sAway || !away || output() != to) return;
  if (!playing(to)) {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC), dispatch_get_main_queue(), ^{ startAnew(to, turn); });
    return;
  }
  sAway = true;
  const bool set = setOutput(away) && output() == away;
  AGENT("the music stream starts anew: %{public}s", set ? "sound moved to the speaker" : "the sound did not move");
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, kAwayMs * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{ comeBack(to, away, 0); });
}

static void recordingChanged(void)
{
  const bool now = sMic && playing(sMic);
  if (now == sRecording) return;
  sRecording = now;
  const unsigned turn = ++sTurn;
  const AudioObjectID to = output();
  if (now || !overBluetooth(to) || !playing(to)) return;
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, kAfterStopMs * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{ startAnew(to, turn); });
}

static void inputChanged(void)
{
  if (!sMic || clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - sAppeared > kChosenBySystemMs * NSEC_PER_MSEC || !overBluetooth(input())) return;
  const AudioObjectPropertyAddress at = {kAudioHardwarePropertyDefaultInputDevice, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
  const OSStatus rc = AudioObjectSetPropertyData(kAudioObjectSystemObject, &at, 0, NULL, sizeof sMic, &sMic);
  AGENT("this microphone in place of the headset's own input: %d, %{public}s", (int)rc, input() == sMic ? "done" : "not yet");
}

static void devicesChanged(void)
{
  const AudioObjectID mic = deviceWithUID(CFSTR(kMicDeviceUID));
  if (mic != sMic) {
    sMic = mic;
    sAppeared = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    const AudioObjectPropertyAddress running = {kAudioDevicePropertyDeviceIsRunningSomewhere, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    if (mic) AudioObjectAddPropertyListenerBlock(mic, &running, dispatch_get_main_queue(), ^(UInt32 n, const AudioObjectPropertyAddress *p) {
      (void)n; (void)p;
      recordingChanged();
    });
    recordingChanged();
    inputChanged();
  }
}

static int restoreAgent(void)
{
  signal(SIGINT, SIG_IGN);
  signal(SIGTERM, SIG_IGN);
  for (size_t i = 0; i < 2; ++i) {
    dispatch_source_t end = dispatch_source_create(DISPATCH_SOURCE_TYPE_SIGNAL, i ? SIGTERM : SIGINT, 0, dispatch_get_main_queue());
    dispatch_source_set_event_handler(end, ^{ if (!sAway) exit(0); });   // never between away and back
    dispatch_resume(end);
  }
  static const AudioObjectPropertySelector selectors[] = {kAudioHardwarePropertyDevices, kAudioHardwarePropertyServiceRestarted,
                                                             kAudioHardwarePropertyDefaultInputDevice};
  for (size_t i = 0; i < 3; ++i) {
    const AudioObjectPropertyAddress at = {selectors[i], kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    AudioObjectAddPropertyListenerBlock(kAudioObjectSystemObject, &at, dispatch_get_main_queue(), ^(UInt32 n, const AudioObjectPropertyAddress *p) {
      if (n && p->mSelector == kAudioHardwarePropertyServiceRestarted) sMic = 0;
      if (n && p->mSelector == kAudioHardwarePropertyDefaultInputDevice) inputChanged();
      else devicesChanged();
    });
  }
  dispatch_async(dispatch_get_main_queue(), ^{ devicesChanged(); });
  AGENT("started");
  dispatch_main();
}
