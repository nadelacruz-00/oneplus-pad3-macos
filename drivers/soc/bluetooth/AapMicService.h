// SPDX-License-Identifier: BSD-2-Clause-Patent
// ErhaiAapMic: what a program needs to record from an AirPods headset (AapMic.h). Only root and coreaudiod's user may open it: the
// microphone permission of macOS does not cover it. One program records at a time; the microphone stops when that program closes
// the service or ends.
//
// Calls (IOConnectCallMethod):
//   0  status: 8 numbers out, AapMicStatus
//   1  record: 1 number in, 1 starts and 0 stops
//   2  read:   up to 4096 bytes out: whole channel messages, each after its length (16 bits)
//   3  try:    LAB: a body of up to 64 bytes in, opcode 0x58 only, sent as it is
#pragma once
#include <IOKit/IOService.h>
#include "AapMic.h"

namespace sm8750bt { struct ErhaiBtUartIrq; }

enum AapMicStatus : unsigned { kAapMicChannel, kAapMicState, kAapMicStarts, kAapMicMessages, kAapMicDropped, kAapMicLongestGapUs,
                               kAapMicRefused, kAapMicLastAnswer, kAapMicStatusCount };

class ErhaiAapMic : public IOService {
  OSDeclareDefaultStructors(ErhaiAapMic)
  IOLock *fLock = nullptr;
  sm8750bt::AapMicQueue *fQueue = nullptr;
  sm8750bt::ErhaiBtUartIrq *fWake = nullptr;
  void *fOwner = nullptr;
  uint8_t fExtra[sm8750bt::AapMic::kMaxMessage] = {};
  uint32_t fExtraBytes = 0;
  uint32_t fEmptyReads = 0;   // in a row
  bool fWant = false;
  uint64_t fStatus[kAapMicStatusCount] = {};

 public:
  static ErhaiAapMic *publish(IOService *owner, sm8750bt::ErhaiBtUartIrq *wake);
  void free() override;
  IOReturn newUserClient(task_t owningTask, void *securityID, UInt32 type, OSDictionary *properties, IOUserClient **handler) override;
  IOReturn newUserClient(task_t owningTask, void *securityID, UInt32 type, IOUserClient **handler) override;

  // The driver's thread.
  bool wanted() const { return __atomic_load_n(&fWant, __ATOMIC_ACQUIRE); }
  void takeExtra(sm8750bt::AapMic &mic);
  void audio(const uint8_t *message, size_t bytes);
  void update(const sm8750bt::AapMic &mic);

  // A program, named by its client object.
  void status(uint64_t *out);
  IOReturn record(void *client, bool on);
  IOReturn read(void *client, uint8_t *out, uint32_t *bytes);
  IOReturn attempt(const uint8_t *body, uint32_t bytes);
  void closed(void *client);
};
