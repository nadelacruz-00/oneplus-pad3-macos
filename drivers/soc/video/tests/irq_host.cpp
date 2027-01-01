// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host tests for VideoIrq.h: the power-off waits for a handler still running however long it takes; a busy decoder's back-to-back
// messages never count as a storm; only a stuck line does, and a new enable judges it afresh. No clear loses a message's wakeup.
#include "../VideoIrq.h"
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <thread>

int main ()
{
  for (uint32_t status = 0; status <= 4u; status += 4u) {
    // The firmware raises a message after the handler read the status: the clear takes its interrupt away.
    bool line = true, looked = false;
    const bool handled = video_irq::acknowledge (status, 4u, [&] { line = false; }, [&] { looked = !line; });
    assert (looked && handled == (status == 4u));
  }
  {
    volatile uint32_t inFlight = 1;
    std::atomic<bool> left { false };
    std::thread handler ([&] {
      std::this_thread::sleep_for (std::chrono::milliseconds (40));   // longer than the old 10 x 1 ms bound
      left.store (true);
      __atomic_store_n (&inFlight, 0u, __ATOMIC_SEQ_CST);
    });
    video_irq::quiesce (inFlight, [] { std::this_thread::yield (); });
    assert (left.load ());
    handler.join ();
  }
  {
    video_irq::Storm s;
    for (unsigned i = 0; i < 1000000; ++i) assert (!s.note (true, i, 100));   // re-raised messages: handled
    for (unsigned i = 0; i < 64; ++i) assert (!s.note (false, 2000000 + i, 100));
  }
  {
    video_irq::Storm s;
    bool tripped = false;
    for (unsigned i = 0; i < 100000 && !tripped; ++i) tripped = s.note (false, 10 + i / 1000, 100);
    assert (tripped);
    video_irq::Storm fresh;   // the next enable
    assert (!fresh.note (false, 0, 100) && fresh.unhandled == 1);
  }
  {
    // Unhandled interrupts spread wider than 100 ms apart restart the count: never a storm.
    video_irq::Storm s;
    for (unsigned i = 0; i < 200000; ++i) assert (!s.note (i % 2, uint64_t (i) * 101, 100));
  }
  std::printf ("video-irq: all tests passed\n");
  return 0;
}
