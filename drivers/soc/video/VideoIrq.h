// SPDX-License-Identifier: BSD-2-Clause-Patent
// The decoder interrupt's thread-side rules (Sm8750Video.cpp irisPrimaryIrq / irisIrqDisable), without hardware.
#pragma once
#include <stdint.h>

namespace video_irq {

// Linux synchronize_irq: once the line is disabled and the handler told to stand down, wait until a handler already running on
// another CPU has left. A primary handler never blocks, so this is as long as one handler; `relax` paces the spin.
template <class Relax> void quiesce (volatile uint32_t &inFlight, Relax relax)
{
  while (__atomic_load_n (&inFlight, __ATOMIC_SEQ_CST)) relax ();
}

// A line asserted with nothing to clear (no A2H and no watchdog bit) re-enters the handler at once and would hold the CPU. Linux's
// rule for a stuck line (kernel/irq/spurious.c note_interrupt): 99,900 of 100,000 interrupts unhandled, the unhandled count
// restarting after 100 ms without one. A message raised again right after the clear is handled, not stuck. Reset at every enable
// (a session's start, a power-up): the line is judged afresh.
struct Storm {
  uint32_t count = 0, unhandled = 0;
  uint64_t lastUnhandled = 0;
  bool note (bool handled, uint64_t now, uint64_t ticks100ms)
  {
    if (!handled) {
      unhandled = (lastUnhandled && now - lastUnhandled > ticks100ms) ? 1 : unhandled + 1;
      lastUnhandled = now;
    }
    if (++count < 100000) return false;
    const bool stuck = unhandled > 99900;
    count = 0;
    unhandled = 0;
    return stuck;
  }
};

}  // namespace video_irq
