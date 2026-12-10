// SPDX-License-Identifier: MIT
// Command-buffer presentation gating and failed-command callback/signal ordering contract.

#pragma once

#include <cstdint>
#include <mutex>
#include <utility>
#include <vector>

// Matches MTLCommandBufferStatusCompleted (4) in MacOSX26.1.sdk Metal/MTLCommandBuffer.h.
inline bool nmb_should_present_drawable_for_status(uint64_t status) {
  return status == 4;
}

// Pure state machine mirroring NBCommandBuffer's callback, late-registration, and
// encoded-signal drain ordering under a dedicated callback mutex (never @synchronized(self)).
template <typename Handler, typename EventPtr>
struct NmbCommandBufferCallbackState {
  std::mutex lock;
  bool scheduling_delivered = false;
  bool completion_delivered = false;
  std::vector<Handler> scheduled_handlers;
  std::vector<Handler> completed_handlers;
  std::vector<std::pair<EventPtr, uint64_t>> encoded_signals;

  struct FinishBatch {
    std::vector<Handler> scheduled;
    std::vector<Handler> completed;
    std::vector<std::pair<EventPtr, uint64_t>> signals;
    bool leave_scheduling = false;
  };

  void record_signal(EventPtr event, uint64_t value) {
    std::lock_guard<std::mutex> guard(lock);
    encoded_signals.emplace_back(std::move(event), value);
  }

  std::vector<std::pair<EventPtr, uint64_t>> drain_signals() {
    std::lock_guard<std::mutex> guard(lock);
    std::vector<std::pair<EventPtr, uint64_t>> out;
    out.swap(encoded_signals);
    return out;
  }

  // Returns true if scheduling already ran and the caller must invoke `handler` immediately.
  bool add_scheduled(Handler handler) {
    std::lock_guard<std::mutex> guard(lock);
    if (scheduling_delivered)
      return true;
    scheduled_handlers.push_back(std::move(handler));
    return false;
  }

  // Returns true if completion already delivered and the caller must invoke `handler` immediately.
  bool add_completed(Handler handler) {
    std::lock_guard<std::mutex> guard(lock);
    if (completion_delivered)
      return true;
    completed_handlers.push_back(std::move(handler));
    return false;
  }

  // Captures un-delivered scheduled handlers BEFORE completed handlers and encoded signals.
  FinishBatch begin_finish() {
    std::lock_guard<std::mutex> guard(lock);
    FinishBatch batch;
    if (!scheduling_delivered) {
      scheduling_delivered = true;
      batch.leave_scheduling = true;
      batch.scheduled.swap(scheduled_handlers);
    }
    batch.completed.swap(completed_handlers);
    batch.signals.swap(encoded_signals);
    return batch;
  }

  std::vector<Handler> mark_completed_and_drain_late() {
    std::lock_guard<std::mutex> guard(lock);
    completion_delivered = true;
    std::vector<Handler> late;
    late.swap(completed_handlers);
    return late;
  }
};
