// SPDX-License-Identifier: BSD-2-Clause-Patent
// Origin: https://github.com/lenzhang/UniXNU-xiaomipad8pro commit 751a0a12a6169c1af1d1d9f3e2b7ae2a8bd004cb
// Shared C ABI: the live stream, open to an administrator or platform code with the org.erhai.camera.client entitlement.
#pragma once
#include <stdint.h>

enum { kSm8750CameraRear = 1, kSm8750CameraFront = 2 };
// Bayer order of the first two rows of the raw frame.
enum { kSm8750CameraRGGB = 0, kSm8750CameraGRBG = 1, kSm8750CameraGBRG = 2, kSm8750CameraBGGR = 3 };

// ABI v3. Start owns one sensor and one ring until Stop/close. A connection
// starts at most once. Wait sleeps until it leases a ready slot or times out;
// Release must return that slot's sequence. Memory 1 exposes only the payloads.
#define kSm8750CameraLiveVersion 3u
#define kSm8750CameraSlotBytes (16u * 1024u * 1024u)
enum { kSm8750CameraSlots = 3 };
enum {
  kSm8750CameraLiveStart = 2,
  kSm8750CameraLiveStop,
  kSm8750CameraLiveInfo,
  kSm8750CameraLiveWait,
  kSm8750CameraLiveRelease,
  kSm8750CameraLiveLens,
};
enum { kSm8750CameraMemoryRing = 1 };
enum { kSm8750CameraStarting = 1, kSm8750CameraStreaming, kSm8750CameraStopped, kSm8750CameraFailed };

typedef struct {
  uint32_t version, sensor;
} Sm8750CameraLiveStartArgs;

typedef struct {
  uint32_t version, slot;
  uint64_t sequence;
} Sm8750CameraLiveReleaseArgs;

typedef struct {
  uint32_t version, sensor, slot, width, height, stride, bayer, black;
  uint32_t exposure, gain, gainUnit, bytes;
  uint64_t sequence, sofTicks, drops;
  uint32_t turn;     // the raw frame turned clockwise by turn x 90 degrees is upright as the device is held
  uint32_t lineNs;   // from one row's exposure to the next
} Sm8750CameraLiveFrame;

// The rear lens: 0 at rest, 1023 the highest current. LiveLens asks for a position and returns at once with the last move made;
// movedTicks is the host time of that move's start. Off: the stream is still starting.
enum { kSm8750CameraLensKeep = 0xffffffffu };   // as a position: only report
enum { kSm8750CameraLensOff, kSm8750CameraLensOn, kSm8750CameraLensFailed };
typedef struct {
  uint32_t version, position;
} Sm8750CameraLiveLensArgs;

typedef struct {
  uint32_t version, state, position, moves;
  uint64_t movedTicks;
  uint8_t stored[6], reserved[2];   // the module's factory positions, as its EEPROM has them
} Sm8750CameraLiveLensState;

typedef struct {
  uint32_t version, sensor, state, failedStep, guardFault, smmuFault, cleanOff, aeSamples;
  uint64_t produced, dropped, paced;
} Sm8750CameraLiveStatus;
