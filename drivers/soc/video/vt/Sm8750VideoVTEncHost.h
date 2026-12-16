// SPDX-License-Identifier: BSD-2-Clause-Patent
// Copyright (c) 2026 OnePlus Pad 2 Pro macOS Port Contributors.
// Kernel host boundary between Sm8750VideoVTHost and the H.264 hardware encoder session.
#pragma once
#include <stdint.h>
#include <kern/task.h>
#include "Sm8750VideoVTWire.h"

namespace sm8750video {
namespace vtenc {

struct HostCallbacks {
  void *transport = nullptr;
  bool (*send)(void *, const uint8_t *, uint32_t) = nullptr;
  task_t task = nullptr;
  int pid = 0;
};

// Returns true for all VideoToolbox paravirtualized encoder message types (guest & host).
inline bool isEncoderMessage(uint32_t type)
{
  using vtwire::cc;
  switch (type) {
  case cc("+enc"): case cc("-enc"):
  case cc("esup"): case cc("ecop"): case cc("eset"): case cc("emul"):
  case cc("esta"): case cc("epfr"): case cc("efrm"): case cc("ecfr"): case cc("einv"):
  case cc("Epba"): case cc("Efds"): case cc("Eemt"):
  case cc("ebps"): case cc("eeps"): case cc("ests"): case cc("etil"):
  case cc("epti"): case cc("ecti"): case cc("emif"):
    return true;
  default:
    return false;
  }
}

} // namespace vtenc
} // namespace sm8750video

extern "C" {
// Returns the number of encoder inventory entries appended into entries[].
unsigned sm8750_video_vtenc_inventory(vtwire::Plist *plist, int *entries, unsigned maxEntries);
// Handle one validated vtpv message whose type satisfies isEncoderMessage().
int sm8750_video_vtenc_message(void **sessionSlot, const sm8750video::vtenc::HostCallbacks *cb,
                              const uint8_t *message, uint32_t size,
                              const uint32_t *surfaces, unsigned surfaceCount);
// Tear down and free an active encoder session on client close.
void sm8750_video_vtenc_destroy(void **sessionSlot);
// Whether the session is the one a message's UUID names.
bool sm8750_video_vtenc_owns(const void *session, const uint8_t uuid[16]);
}
