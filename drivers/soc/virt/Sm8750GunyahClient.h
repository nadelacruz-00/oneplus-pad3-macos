// SPDX-License-Identifier: BSD-2-Clause-Patent
// The user client of Sm8750Gunyah. One connection is one virtual machine; closing it, also by the death of the process, stops the
// machine and takes its memory back. Open to programs with the entitlement com.apple.security.hypervisor, as Hypervisor.framework.
#pragma once
#include <stdint.h>

#define SM8750_GUNYAH_SERVICE "Sm8750Gunyah"
#define SM8750_GUNYAH_CHUNK (2ull << 20)   // the guest's RAM is a multiple of this
#define SM8750_GUNYAH_RAM_LABEL 0x52414du // "RAM", the label of its shm node in the RM's device tree

enum {   // external methods
  // in: bytes of RAM, where the caller maps it, in place of what is there
  kSm8750GunyahCreate,
  // in: offset of the RM's device tree in the image, bytes it may grow to in place; structure in: the image; out: vCPUs. The first
  // vCPU enters the image at its first byte. The RM puts it where the tree says, and RAM too.
  kSm8750GunyahStart,
  // Wakes every vCPU thread with kSm8750GunyahEventExit, waits for them, and takes the machine down.
  kSm8750GunyahStop,
  kSm8750GunyahMethods,
};

enum {   // external traps: every request to a guest's device takes a few, and an empty method costs 1.5 us, an empty trap 0.3
  // vCPU, Sm8750GunyahEvent *. Returns when the vCPU needs the caller, which answers the last read in `value`, otherwise 0.
  kSm8750GunyahRun,
  // label of a doorbell in the RM's device tree
  kSm8750GunyahRing,
  kSm8750GunyahTraps,
};

enum {
  kSm8750GunyahEventNone,   // run again, with the value of this one: an answer that the hypervisor has not taken yet
  kSm8750GunyahEventRead,
  kSm8750GunyahEventWrite,
  kSm8750GunyahEventExit,   // the machine is down; value: how
};

struct Sm8750GunyahEvent {
  uint64_t event, address, width, value;
};

enum {
  kSm8750GunyahExitFailed,   // it crashed, or was stopped
  kSm8750GunyahExitOff,
  kSm8750GunyahExitReset,
};
