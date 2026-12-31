// SPDX-License-Identifier: BSD-2-Clause-Patent
// Copyright (c) 2026 OnePlus Pad 2 Pro macOS Port Contributors.
// A worker that goes on through system sleep reaches the core only while it has power: not while the system sleeps (VideoSleepGate.h),
// and not after a wake that did not bring the core back (vload::Sessions::take).
#include <atomic>
#include <cassert>
#include <cstdio>
#include "EncHostFixture.h"
#include "VideoLoad.h"
#include "VideoSleepGate.h"
using namespace sm8750video;

namespace {
struct Owner { int error = 0; };
struct Core {
  IOLock *lock = IOLockAlloc();
  SleepGate gate;
  vload::Sessions sessions;
  Owner owner, *owners[vload::kMaxSessions] = {&owner};
  bool powered = true;
  std::atomic<unsigned> used{0};
  // What each of the driver's session calls does.
  int call(uint32_t sid)
  {
    const SleepGate::Hold hold(lock, gate);
    Owner *o;
    const int rc = sessions.take(owners, sid, o);
    if (!rc) {
      assert(powered && o == &owner);
      ++used;
    }
    return rc;
  }
  void sleep()
  {
    IOLockLock(lock);
    gate.close();
    powered = false;
    IOLockUnlock(lock);
  }
  void wake(int error)
  {
    IOLockLock(lock);
    powered = !error;
    owner.error = error;
    gate.open(lock);
    IOLockUnlock(lock);
  }
  bool advances(unsigned from) const
  {
    for (unsigned ms = 0; ms < 2000 && used == from; ++ms) IOSleep(1);
    return used != from;
  }
};
}

int main()
{
  Core core;
  uint32_t sid = 0;
  assert(!core.sessions.acquire(&sid) && core.sessions.index(sid) == 0);
  assert(core.call(sid + 1) == -22);
  int ended = 0;
  std::thread worker([&] {
    while (!(ended = core.call(sid))) std::this_thread::yield();
  });
  assert(core.advances(core.used));

  core.sleep();
  const unsigned asleep = core.used;
  IOSleep(50);
  assert(core.used == asleep);
  core.wake(0);
  assert(core.advances(asleep));

  core.sleep();
  const unsigned again = core.used;
  constexpr int kFailed = -17;
  core.wake(kFailed);
  worker.join();
  assert(ended == kFailed && core.used == again);
  IOLockFree(core.lock);
  std::printf("sleep_gate_host: PASS\n");
}
