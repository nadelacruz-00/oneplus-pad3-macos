// SPDX-License-Identifier: BSD-2-Clause-Patent
// The sound device "AirPods HD Mic": an input of one channel at 48 kHz, there while an AirPods headset is connected. coreaudiod's
// plug-in host loads it (CoreAudio/AudioServerPlugIn.h). The headset's microphone runs while a program records, and two seconds
// longer: calls close and open their input again.
// Voice Isolation (Isolation.h) works on the sound before programs get it; erhai-airpods-mic isolation on|off is its switch.
// After the microphone stops, the headset often plays in one ear only: the agent (Restore.h) sees to that.
//
// MIC_LOAD_TEST builds a plug-in for a tablet without the driver's service: the device is always there and gives a quiet tone.
#include <CoreAudio/AudioServerPlugIn.h>
#include <mach/mach_time.h>
#include <os/log.h>
#include <pthread.h>
#include <unistd.h>
#include "Isolation.h"
#include "MicSource.h"

enum { kDevice = 2, kStream = 3, kPeriod = 16384 };
#define kLinger (2ull * NSEC_PER_SEC)

static AudioServerPlugInHostRef gHost;
static _Atomic uint32_t gReferences = 1;
static io_connect_t gConnection;          // set before the threads start
static _Atomic bool gPresent;
static double gTicksPerSample;

static pthread_mutex_t gLock = PTHREAD_MUTEX_INITIALIZER;   // gUsers, the clock's start, and writing to the timeline
static unsigned gUsers;                                     // programs that record
static _Atomic bool gRunning;
static _Atomic uint64_t gAnchor;                            // the host time of sample 0
static pthread_cond_t gStarted = PTHREAD_COND_INITIALIZER;
static MicTimeline gTimeline;

static _Atomic bool gIsolationWanted = true;                // the setting, kept in the host's storage
static _Atomic bool gIsolationBroken;                       // it does not work in this process
static _Atomic uint32_t gIsolationDelay;                    // samples; 0: not in use. Changes only while nothing records

#define LOG(...) os_log(OS_LOG_DEFAULT, "airpods-mic: " __VA_ARGS__)

static uint64_t samplesNow(void)
{
  return (uint64_t)((double)(mach_absolute_time() - atomic_load(&gAnchor)) / gTicksPerSample);
}

// ---------------------------------------------------------------------------------------------------------------- the audio
typedef struct { MicDecoder decoder; float samples[4 * kMicFrameSamples]; size_t have; unsigned frames; Isolation isolation; } Batch;
_Static_assert(sizeof((Batch *)0)->samples / sizeof(float) == kIsolationMost, "the effect takes a whole batch");

// Without a program that records the audio is dropped.
static void flush(Batch *b)
{
  if (b->isolation.unit) {
    const OSStatus rc = IsolationRun(&b->isolation, b->samples, b->have);
    if (rc) {   // the microphone goes on without it
      LOG("Voice Isolation stopped: %d", (int)rc);
      IsolationClose(&b->isolation);
      atomic_store(&gIsolationBroken, true);
    }
  }
  for (size_t i = 0; i < b->have; ++i) b->samples[i] = MicLevel(b->samples[i]);
  pthread_mutex_lock(&gLock);
  if (b->have && gUsers) MicTimelineWrite(&gTimeline, b->samples, b->have, samplesNow());
  pthread_mutex_unlock(&gLock);
  b->have = 0;
}

static void frame(void *context, const uint8_t *data, uint32_t bytes, uint32_t counter)
{
  (void)counter;
  Batch *b = context;
  ++b->frames;
  b->have += MicDecode(&b->decoder, data, bytes, b->samples + b->have);
  if (b->have + kMicFrameSamples > sizeof b->samples / sizeof b->samples[0]) flush(b);
}

static bool used(void)
{
  pthread_mutex_lock(&gLock);
  const bool yes = gUsers != 0;
  pthread_mutex_unlock(&gLock);
  return yes;
}

// The effect as the delay in use says.
static void isolate(Batch *b)
{
  const bool want = atomic_load(&gIsolationDelay) && !atomic_load(&gIsolationBroken);
  if (want == (b->isolation.unit != NULL)) return;
  if (!want) return IsolationClose(&b->isolation);
  const OSStatus rc = IsolationOpen(&b->isolation);
  if (rc) atomic_store(&gIsolationBroken, true);
  LOG("Voice Isolation: %d", (int)rc);
}

// One recording, from a program's start to two seconds after the last one's stop.
static void record(Batch *batch)
{
  memset(batch, 0, sizeof *batch);
  const OSStatus opened = MicDecoderOpen(&batch->decoder);
  const kern_return_t started = gConnection ? MicRecord(gConnection, true) : kIOReturnNoDevice;
  LOG("recording: decoder %d, driver %#x", (int)opened, started);
  unsigned bad = 0;
  uint64_t last = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
#ifdef MIC_LOAD_TEST
  double angle = 0;
#endif
  for (;;) {
    usleep(10000);
    isolate(batch);
    const uint64_t now = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    if (used()) last = now;
    else if (now - last >= kLinger) break;
#ifdef MIC_LOAD_TEST
    if (atomic_load(&gTimeline.end) < samplesNow() + kMicLead) {
      for (size_t i = 0; i < 1440; ++i, angle += 440 * 2 * M_PI / kMicRate) batch->samples[i] = 0.005f * (float)sin(angle);
      batch->have = 1440;
    }
#else
    uint8_t buffer[4096];
    size_t n;
    while (!opened && !started && (n = MicRead(gConnection, buffer, sizeof buffer))) {
      const unsigned more = MicParse(buffer, n, frame, batch);
      if (more && n >= 22) LOG("a message of another kind: %02x%02x%02x%02x %02x%02x %02x%02x", buffer[12], buffer[13], buffer[14], buffer[15],
                               buffer[16], buffer[17], buffer[18], buffer[19]);
      bad += more;
    }
#endif
    flush(batch);
  }
  if (!started) MicRecord(gConnection, false);
  LOG("stopped: %u frames, %u bad messages, %u refused by the decoder, %u restarts", batch->frames, bad, batch->decoder.refused,
      gTimeline.restarts);
  IsolationClose(&batch->isolation);
  MicDecoderClose(&batch->decoder);
  (void)frame;
}

static void *work(void *unused)
{
  (void)unused;
  pthread_setname_np("airpods-mic");
  pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
  static Batch batch;
  for (;;) {
    pthread_mutex_lock(&gLock);
    while (!gUsers) pthread_cond_wait(&gStarted, &gLock);
    pthread_mutex_unlock(&gLock);
    record(&batch);
  }
  return NULL;
}

// Puts the setting into use. Its delay is part of the device's latency, which only the host may let change: it stops the programs
// that record, calls PerformChange, and starts them again.
static void isolationSetting(void)
{
  static UInt32 delay;
  if (atomic_load(&gIsolationWanted) && !delay && !atomic_load(&gIsolationBroken)) {
    OSStatus rc;
    delay = IsolationProbe(&rc);
    atomic_store(&gIsolationBroken, !delay);
    LOG("Voice Isolation: %d, delay %u samples", (int)rc, (unsigned)delay);
  }
  const UInt32 want = atomic_load(&gIsolationWanted) && !atomic_load(&gIsolationBroken) ? delay : 0;
  if (want == atomic_load(&gIsolationDelay)) return;
  if (atomic_load(&gPresent)) gHost->RequestDeviceConfigurationChange(gHost, kDevice, want, NULL);
  else atomic_store(&gIsolationDelay, want);
}

// The device comes and goes with the headset's channel.
static void *watch(void *unused)
{
  (void)unused;
  pthread_setname_np("airpods-mic-watch");
  for (unsigned missed = 0;; sleep(1)) {
    isolationSetting();
#ifdef MIC_LOAD_TEST
    const bool there = true;
#else
    uint64_t status[kMicStatusCount] = {0};
    const bool open = MicStatus(gConnection, status) && status[kMicChannel];
    missed = open ? 0 : missed + 1;
    const bool there = open || (missed < 15 && atomic_load(&gPresent));   // the headset drops for seconds as its buds switch
#endif
    (void)missed;
    if (there == atomic_load(&gPresent)) continue;
    atomic_store(&gPresent, there);
    LOG("device %{public}s", there ? "there" : "gone");
    const AudioObjectPropertyAddress changed[2] = {
      {kAudioPlugInPropertyDeviceList, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain},
      {kAudioObjectPropertyOwnedObjects, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain}};
    gHost->PropertiesChanged(gHost, kAudioObjectPlugInObject, 2, changed);
  }
  return NULL;
}

// ------------------------------------------------------------------------------------------------------------- properties
// Every property is answered by one function: its size, and its value when `out` is there.
typedef struct { UInt32 room, size; void *out; bool write; } Answer;

static OSStatus put(Answer *a, const void *value, UInt32 bytes)
{
  a->size = bytes;
  if (!a->write) return noErr;
  if (a->room < bytes) return kAudioHardwareBadPropertySizeError;
  memcpy(a->out, value, bytes);
  return noErr;
}
static OSStatus number(Answer *a, UInt32 v) { return put(a, &v, sizeof v); }
static OSStatus text(Answer *a, CFStringRef v)
{
  if (a->write && a->room >= sizeof v) CFRetain(v);   // the caller releases it
  return put(a, &v, sizeof v);
}
// A list: as much of it as there is room for.
static OSStatus list(Answer *a, const void *items, UInt32 count, UInt32 each)
{
  a->size = count * each;
  if (!a->write) return noErr;
  if (a->size > a->room) a->size = a->room / each * each;
  if (a->size) memcpy(a->out, items, a->size);
  return noErr;
}

static AudioStreamBasicDescription format(void)
{
  return (AudioStreamBasicDescription){.mSampleRate = kMicRate, .mFormatID = kAudioFormatLinearPCM,
                                       .mFormatFlags = kAudioFormatFlagsNativeFloatPacked, .mBytesPerPacket = 4, .mFramesPerPacket = 1,
                                       .mBytesPerFrame = 4, .mChannelsPerFrame = 1, .mBitsPerChannel = 32};
}

static OSStatus plugInProperty(const AudioObjectPropertyAddress *p, UInt32 qualifierBytes, const void *qualifier, Answer *a)
{
  const AudioObjectID device = kDevice;
  const UInt32 devices = atomic_load(&gPresent) ? 1 : 0;
  switch (p->mSelector) {
  case kAudioObjectPropertyBaseClass: return number(a, kAudioObjectClassID);
  case kAudioObjectPropertyClass: return number(a, kAudioPlugInClassID);
  case kAudioObjectPropertyOwner: return number(a, kAudioObjectUnknown);
  case kAudioObjectPropertyManufacturer: return text(a, CFSTR("onepluspad-2pro-macos"));
  case kAudioObjectPropertyOwnedObjects:
  case kAudioPlugInPropertyDeviceList: return list(a, &device, devices, sizeof device);
  case kAudioPlugInPropertyTranslateUIDToDevice: {
    if (!a->write) return number(a, 0);
    if (qualifierBytes != sizeof(CFStringRef) || !qualifier) return kAudioHardwareBadPropertySizeError;
    const CFStringRef uid = *(const CFStringRef *)qualifier;
    return number(a, devices && uid && CFEqual(uid, CFSTR(kMicDeviceUID)) ? kDevice : kAudioObjectUnknown);
  }
  case kAudioPlugInPropertyResourceBundle: return text(a, CFSTR(""));
  case kAudioObjectPropertyCustomPropertyInfoList: {
    static const AudioServerPlugInCustomPropertyInfo own[2] = {
      {kMicIsolation, kAudioServerPlugInCustomPropertyDataTypeCFPropertyList, kAudioServerPlugInCustomPropertyDataTypeNone},
      {kMicIsolationDelay, kAudioServerPlugInCustomPropertyDataTypeCFPropertyList, kAudioServerPlugInCustomPropertyDataTypeNone}};
    return list(a, own, 2, sizeof own[0]);
  }
  case kMicIsolation: {
    const CFBooleanRef on = atomic_load(&gIsolationWanted) ? kCFBooleanTrue : kCFBooleanFalse;
    return put(a, &on, sizeof on);   // a constant: nothing to retain
  }
  case kMicIsolationDelay: {
    CFNumberRef n = NULL;   // the caller releases it
    const int samples = (int)atomic_load(&gIsolationDelay);
    if (a->write && a->room >= sizeof n) n = CFNumberCreate(NULL, kCFNumberIntType, &samples);
    return put(a, &n, sizeof n);
  }
  default: return kAudioHardwareUnknownPropertyError;
  }
}

static OSStatus deviceProperty(const AudioObjectPropertyAddress *p, Answer *a)
{
  const AudioObjectID device = kDevice, stream = kStream;
  const bool in = p->mScope != kAudioObjectPropertyScopeOutput;
  switch (p->mSelector) {
  case kAudioObjectPropertyBaseClass: return number(a, kAudioObjectClassID);
  case kAudioObjectPropertyClass: return number(a, kAudioDeviceClassID);
  case kAudioObjectPropertyOwner: return number(a, kAudioObjectPlugInObject);
  case kAudioObjectPropertyName: return text(a, CFSTR("AirPods HD Mic"));
  case kAudioObjectPropertyManufacturer: return text(a, CFSTR("onepluspad-2pro-macos"));
  case kAudioDevicePropertyDeviceUID: return text(a, CFSTR(kMicDeviceUID));
  case kAudioDevicePropertyModelUID: return text(a, CFSTR("org.erhai.airpods-mic.model"));
  case kAudioDevicePropertyTransportType: return number(a, kAudioDeviceTransportTypeVirtual);
  case kAudioDevicePropertyRelatedDevices: return list(a, &device, 1, sizeof device);
  case kAudioDevicePropertyClockDomain: return number(a, 0);
  case kAudioDevicePropertyDeviceIsAlive: return number(a, atomic_load(&gPresent));
  case kAudioDevicePropertyDeviceIsRunning: return number(a, atomic_load(&gRunning));
  case kAudioDevicePropertyDeviceCanBeDefaultDevice: return number(a, in);
  case kAudioDevicePropertyDeviceCanBeDefaultSystemDevice: return number(a, 0);
  case kAudioDevicePropertyLatency: return number(a, in ? kMicLead + atomic_load(&gIsolationDelay) : 0);
  case kAudioDevicePropertySafetyOffset: return number(a, 0);
  case kAudioDevicePropertyIsHidden: return number(a, 0);
  case kAudioDevicePropertyZeroTimeStampPeriod: return number(a, kPeriod);
  case kAudioObjectPropertyOwnedObjects:
  case kAudioDevicePropertyStreams: return list(a, &stream, in ? 1 : 0, sizeof stream);
  case kAudioObjectPropertyControlList: return list(a, NULL, 0, sizeof(AudioObjectID));
  case kAudioDevicePropertyNominalSampleRate: {
    const Float64 rate = kMicRate;
    return put(a, &rate, sizeof rate);
  }
  case kAudioDevicePropertyAvailableNominalSampleRates: {
    const AudioValueRange range = {kMicRate, kMicRate};
    return list(a, &range, 1, sizeof range);
  }
  case kAudioDevicePropertyPreferredChannelsForStereo: {
    const UInt32 channels[2] = {1, 1};
    return put(a, channels, sizeof channels);
  }
  case kAudioDevicePropertyPreferredChannelLayout: {
    const AudioChannelLayout layout = {.mChannelLayoutTag = kAudioChannelLayoutTag_Mono};
    return put(a, &layout, offsetof(AudioChannelLayout, mChannelDescriptions));
  }
  default: return kAudioHardwareUnknownPropertyError;
  }
}

static OSStatus streamProperty(const AudioObjectPropertyAddress *p, Answer *a)
{
  const AudioStreamBasicDescription f = format();
  switch (p->mSelector) {
  case kAudioObjectPropertyBaseClass: return number(a, kAudioObjectClassID);
  case kAudioObjectPropertyClass: return number(a, kAudioStreamClassID);
  case kAudioObjectPropertyOwner: return number(a, kDevice);
  case kAudioObjectPropertyOwnedObjects: return list(a, NULL, 0, sizeof(AudioObjectID));
  case kAudioStreamPropertyIsActive: return number(a, 1);
  case kAudioStreamPropertyDirection: return number(a, 1);   // input
  case kAudioStreamPropertyTerminalType: return number(a, kAudioStreamTerminalTypeMicrophone);
  case kAudioStreamPropertyStartingChannel: return number(a, 1);
  case kAudioStreamPropertyLatency: return number(a, 0);
  case kAudioStreamPropertyVirtualFormat:
  case kAudioStreamPropertyPhysicalFormat: return put(a, &f, sizeof f);
  case kAudioStreamPropertyAvailableVirtualFormats:
  case kAudioStreamPropertyAvailablePhysicalFormats: {
    const AudioStreamRangedDescription r = {f, {kMicRate, kMicRate}};
    return list(a, &r, 1, sizeof r);
  }
  default: return kAudioHardwareUnknownPropertyError;
  }
}

static OSStatus answer(AudioObjectID object, const AudioObjectPropertyAddress *p, UInt32 qualifierBytes, const void *qualifier, Answer *a)
{
  if (!p) return kAudioHardwareIllegalOperationError;
  switch (object) {
  case kAudioObjectPlugInObject: return plugInProperty(p, qualifierBytes, qualifier, a);
  case kDevice: return deviceProperty(p, a);
  case kStream: return streamProperty(p, a);
  default: return kAudioHardwareBadObjectError;
  }
}

static Boolean HasProperty(AudioServerPlugInDriverRef d, AudioObjectID object, pid_t pid, const AudioObjectPropertyAddress *p)
{
  (void)d; (void)pid;
  Answer a = {0};
  return answer(object, p, 0, NULL, &a) == noErr;
}

static OSStatus IsPropertySettable(AudioServerPlugInDriverRef d, AudioObjectID object, pid_t pid, const AudioObjectPropertyAddress *p, Boolean *out)
{
  if (!out) return kAudioHardwareIllegalOperationError;
  *out = object == kAudioObjectPlugInObject && p && p->mSelector == kMicIsolation;
  return HasProperty(d, object, pid, p) ? noErr : kAudioHardwareUnknownPropertyError;
}

static OSStatus GetPropertyDataSize(AudioServerPlugInDriverRef d, AudioObjectID object, pid_t pid, const AudioObjectPropertyAddress *p,
                                    UInt32 qualifierBytes, const void *qualifier, UInt32 *size)
{
  (void)d; (void)pid;
  Answer a = {0};
  const OSStatus rc = answer(object, p, qualifierBytes, qualifier, &a);
  if (size) *size = a.size;
  return size ? rc : kAudioHardwareIllegalOperationError;
}

static OSStatus GetPropertyData(AudioServerPlugInDriverRef d, AudioObjectID object, pid_t pid, const AudioObjectPropertyAddress *p,
                                UInt32 qualifierBytes, const void *qualifier, UInt32 room, UInt32 *size, void *out)
{
  (void)d; (void)pid;
  if (!size || !out) return kAudioHardwareIllegalOperationError;
  Answer a = {.room = room, .out = out, .write = true};
  const OSStatus rc = answer(object, p, qualifierBytes, qualifier, &a);
  if (!rc) *size = a.size;
  return rc;
}

static OSStatus SetPropertyData(AudioServerPlugInDriverRef d, AudioObjectID object, pid_t pid, const AudioObjectPropertyAddress *p,
                                UInt32 qualifierBytes, const void *qualifier, UInt32 bytes, const void *data)
{
  (void)qualifierBytes; (void)qualifier;
  if (object == kAudioObjectPlugInObject && p && p->mSelector == kMicIsolation) {
    const CFTypeRef on = bytes == sizeof on && data ? *(const CFTypeRef *)data : NULL;
    if (!on || CFGetTypeID(on) != CFBooleanGetTypeID()) return kAudioHardwareIllegalOperationError;
    atomic_store(&gIsolationWanted, CFBooleanGetValue(on));   // the watch thread puts it into use
    gHost->WriteToStorage(gHost, CFSTR("isolation"), on);
    const AudioObjectPropertyAddress changed = {kMicIsolation, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    gHost->PropertiesChanged(gHost, kAudioObjectPlugInObject, 1, &changed);
    return noErr;
  }
  return HasProperty(d, object, pid, p) ? kAudioHardwareUnsupportedOperationError : kAudioHardwareUnknownPropertyError;
}

// --------------------------------------------------------------------------------------------------------------- recording
static bool ours(AudioObjectID device) { return device == kDevice; }

static OSStatus StartIO(AudioServerPlugInDriverRef d, AudioObjectID device, UInt32 client)
{
  (void)d; (void)client;
  if (!ours(device)) return kAudioHardwareBadObjectError;
  pthread_mutex_lock(&gLock);
  if (!gUsers++) {
    atomic_store(&gAnchor, mach_absolute_time());
    atomic_store(&gRunning, true);
    MicTimelineReset(&gTimeline);
    pthread_cond_signal(&gStarted);
  }
  pthread_mutex_unlock(&gLock);
  return noErr;
}

static OSStatus StopIO(AudioServerPlugInDriverRef d, AudioObjectID device, UInt32 client)
{
  (void)d; (void)client;
  if (!ours(device)) return kAudioHardwareBadObjectError;
  pthread_mutex_lock(&gLock);
  if (gUsers && !--gUsers) atomic_store(&gRunning, false);
  pthread_mutex_unlock(&gLock);
  return noErr;
}

static OSStatus GetZeroTimeStamp(AudioServerPlugInDriverRef d, AudioObjectID device, UInt32 client, Float64 *sample, UInt64 *host, UInt64 *seed)
{
  (void)d; (void)client;
  if (!ours(device)) return kAudioHardwareBadObjectError;
  const uint64_t at = samplesNow() / kPeriod * kPeriod;
  *sample = (Float64)at;
  *host = atomic_load(&gAnchor) + (uint64_t)((double)at * gTicksPerSample);
  *seed = 1;
  return noErr;
}

static OSStatus WillDoIOOperation(AudioServerPlugInDriverRef d, AudioObjectID device, UInt32 client, UInt32 operation, Boolean *will, Boolean *inPlace)
{
  (void)d; (void)client;
  if (!ours(device)) return kAudioHardwareBadObjectError;
  if (will) *will = operation == kAudioServerPlugInIOOperationReadInput;
  if (inPlace) *inPlace = true;
  return noErr;
}

static OSStatus BeginIOOperation(AudioServerPlugInDriverRef d, AudioObjectID device, UInt32 client, UInt32 operation, UInt32 frames,
                                 const AudioServerPlugInIOCycleInfo *cycle)
{
  (void)d; (void)client; (void)operation; (void)frames; (void)cycle;
  return ours(device) ? noErr : kAudioHardwareBadObjectError;
}

static OSStatus DoIOOperation(AudioServerPlugInDriverRef d, AudioObjectID device, AudioObjectID stream, UInt32 client, UInt32 operation,
                              UInt32 frames, const AudioServerPlugInIOCycleInfo *cycle, void *main, void *secondary)
{
  (void)d; (void)client; (void)secondary; (void)stream;
  if (!ours(device)) return kAudioHardwareBadObjectError;
  if (operation != kAudioServerPlugInIOOperationReadInput || !main) return noErr;
  const Float64 at = cycle->mInputTime.mSampleTime;
  if (at < 0) memset(main, 0, frames * sizeof(float));
  else MicTimelineRead(&gTimeline, (uint64_t)at, main, frames);
  return noErr;
}

// ------------------------------------------------------------------------------------------------------------- the plug-in
static OSStatus Initialize(AudioServerPlugInDriverRef d, AudioServerPlugInHostRef host)
{
  (void)d;
  gHost = host;
  mach_timebase_info_data_t base;
  mach_timebase_info(&base);
  gTicksPerSample = 1e9 * base.denom / base.numer / kMicRate;
  kern_return_t rc;
  gConnection = MicOpen(&rc);
  LOG("loaded: driver %#x, user %u", rc, getuid());
  CFPropertyListRef kept = NULL;
  if (!gHost->CopyFromStorage(gHost, CFSTR("isolation"), &kept) && kept) {
    if (CFGetTypeID(kept) == CFBooleanGetTypeID()) atomic_store(&gIsolationWanted, CFBooleanGetValue(kept));
    CFRelease(kept);
  }
#ifdef MIC_LOAD_TEST
  MicDecoder decoder;
  LOG("load test: decoder %d", (int)MicDecoderOpen(&decoder));
  MicDecoderClose(&decoder);
#else
  if (!gConnection) return kAudioHardwareNotRunningError;
#endif
  pthread_t thread;
  void *(*const jobs[])(void *) = {work, watch};
  for (size_t i = 0; i < sizeof jobs / sizeof jobs[0]; ++i) {
    if (pthread_create(&thread, NULL, jobs[i], NULL)) return kAudioHardwareUnspecifiedError;
    pthread_detach(thread);
  }
  return noErr;
}

static OSStatus CreateDevice(AudioServerPlugInDriverRef d, CFDictionaryRef description, const AudioServerPlugInClientInfo *client, AudioObjectID *out)
{
  (void)d; (void)description; (void)client; (void)out;
  return kAudioHardwareUnsupportedOperationError;
}
static OSStatus DestroyDevice(AudioServerPlugInDriverRef d, AudioObjectID device)
{
  (void)d; (void)device;
  return kAudioHardwareUnsupportedOperationError;
}
static OSStatus DeviceClient(AudioServerPlugInDriverRef d, AudioObjectID device, const AudioServerPlugInClientInfo *client)
{
  (void)d; (void)client;
  return ours(device) ? noErr : kAudioHardwareBadObjectError;
}
static OSStatus PerformChange(AudioServerPlugInDriverRef d, AudioObjectID device, UInt64 action, void *info)
{
  (void)d; (void)info;
  if (!ours(device)) return kAudioHardwareBadObjectError;
  atomic_store(&gIsolationDelay, (uint32_t)action);
  return noErr;
}
static OSStatus AbortChange(AudioServerPlugInDriverRef d, AudioObjectID device, UInt64 action, void *info)
{
  (void)d; (void)action; (void)info;
  return ours(device) ? noErr : kAudioHardwareBadObjectError;
}

static HRESULT QueryInterface(void *d, REFIID id, LPVOID *out);
static ULONG AddRef(void *d) { (void)d; return atomic_fetch_add(&gReferences, 1) + 1; }
static ULONG Release(void *d) { (void)d; return atomic_fetch_sub(&gReferences, 1) - 1; }

static AudioServerPlugInDriverInterface gInterface = {
  NULL, QueryInterface, AddRef, Release, Initialize, CreateDevice, DestroyDevice, DeviceClient, DeviceClient, PerformChange,
  AbortChange, HasProperty, IsPropertySettable, GetPropertyDataSize, GetPropertyData, SetPropertyData, StartIO, StopIO,
  GetZeroTimeStamp, WillDoIOOperation, BeginIOOperation, DoIOOperation, BeginIOOperation};
static AudioServerPlugInDriverInterface *gInterfacePointer = &gInterface;

static HRESULT QueryInterface(void *d, REFIID id, LPVOID *out)
{
  (void)d;
  const CFUUIDRef asked = CFUUIDCreateFromUUIDBytes(NULL, id);
  const bool ours = CFEqual(asked, IUnknownUUID) || CFEqual(asked, kAudioServerPlugInDriverInterfaceUUID);
  CFRelease(asked);
  if (!out) return E_POINTER;
  *out = ours ? &gInterfacePointer : NULL;
  if (ours) AddRef(d);
  return ours ? S_OK : E_NOINTERFACE;
}

__attribute__((visibility("default"))) void *AirPodsMicCreate(CFAllocatorRef allocator, CFUUIDRef type)
{
  (void)allocator;
  return CFEqual(type, kAudioServerPlugInTypeUUID) ? &gInterfacePointer : NULL;
}
