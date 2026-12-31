// SPDX-License-Identifier: BSD-2-Clause-Patent
// Copyright (c) 2026 OnePlus Pad 2 Pro macOS Port Contributors.
// The core is off while the system sleeps, but until the kernel freezes and again before the wake reaches the driver its workers still
// run. Whoever takes the core's lock for a session waits here until the wake is over, whatever became of the core.
#pragma once
#include <IOKit/IOLib.h>
#include <kern/thread.h>

namespace sm8750video {
// Each call with the lock held.
struct SleepGate {
  bool asleep = false;
  void close() { asleep = true; }
  void open(IOLock *lock)
  {
    asleep = false;
    IOLockWakeup(lock, &asleep, false);
  }
  void wait(IOLock *lock)
  {
    while (asleep) IOLockSleep(lock, &asleep, THREAD_UNINT);
  }
  // The lock, taken for a session's call.
  struct Hold {
    IOLock *const lock;
    Hold(IOLock *core, SleepGate &gate) : lock(core)
    {
      IOLockLock(lock);
      gate.wait(lock);
    }
    ~Hold() { IOLockUnlock(lock); }
    Hold(const Hold &) = delete;
  };
};
}
