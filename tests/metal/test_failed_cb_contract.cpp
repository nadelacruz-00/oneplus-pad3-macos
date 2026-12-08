// SPDX-License-Identifier: MIT
// Host contract test for failed command buffer presentation gating and signal/callback ordering.

#include "CommandBufferContract.h"

#include <cassert>
#include <cstdio>
#include <string>
#include <vector>

int main() {
  /* 1. Drawable presentation allowed ONLY on MTLCommandBufferStatusCompleted (4). */
  assert(!nmb_should_present_drawable_for_status(0)); // NotEnqueued
  assert(!nmb_should_present_drawable_for_status(1)); // Enqueued
  assert(!nmb_should_present_drawable_for_status(2)); // Committed
  assert(!nmb_should_present_drawable_for_status(3)); // Scheduled
  assert(nmb_should_present_drawable_for_status(4));  // Completed
  assert(!nmb_should_present_drawable_for_status(5)); // Error

  /* 2. Failed CB advances encoded signals and runs scheduled strictly before completed handlers. */
  NmbCommandBufferCallbackState<int, int> state;
  std::vector<std::string> events;
  state.record_signal(101, 7);
  state.record_signal(102, 9);
  assert(!state.add_scheduled(1));
  assert(!state.add_completed(2));

  auto batch = state.begin_finish();
  assert(batch.leave_scheduling);
  assert(batch.signals.size() == 2);
  assert(batch.signals[0].first == 101 && batch.signals[0].second == 7);
  assert(batch.signals[1].first == 102 && batch.signals[1].second == 9);
  for (int h : batch.scheduled)
    events.push_back("sched-" + std::to_string(h));
  for (int h : batch.completed)
    events.push_back("comp-" + std::to_string(h));

  /* 3. Handler registered during finish window is drained when marked completed, not dropped. */
  assert(!state.add_completed(3));
  assert(state.add_scheduled(4)); // scheduling already delivered -> invoke immediately

  auto late = state.mark_completed_and_drain_late();
  assert(late.size() == 1 && late[0] == 3);
  events.push_back("comp-" + std::to_string(late[0]));

  /* 4. Late completed handler registered after completion runs immediately without queueing. */
  assert(state.add_completed(5));

  assert(events.size() == 3);
  assert(events[0] == "sched-1");
  assert(events[1] == "comp-2");
  assert(events[2] == "comp-3");

  std::printf("PASS: metal failed-cb contract (status==4 present gate, failed signals, scheduled<completed, late handlers)\n");
  return 0;
}
