// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <IOKit/IOLib.h>
#include <IOKit/storage/IOBlockStorageDevice.h>
#include <kern/thread.h>
#include <kern/thread_call.h>
#include "BlockBarrier.h"

namespace {
struct BlockIOResult {
  IOReturn status;
  UInt64 bytes;
  bool dmaHeld = false;
};

// Window reads may overlap. Data transfers and synchronous Data operations take
// tickets on the same FIFO. A completion may synchronously submit more I/O.
template<class Device, unsigned MaxWorkers, bool Ordered>
class BlockIOQueue {
  struct Request {
    Request *next;
    Device *device;
    IOMemoryDescriptor *buffer;
    UInt64 block, count, start, ticket;
    IOStorageCompletion completion;
    BlockIOResult result;
    bool reserved;
  };
  static constexpr unsigned Reserve = 256;
  IOLock *lock;
  thread_call_t delivery;
  Request *pool, *unused, *head, *tail, *doneHead, *doneTail;
  thread_t threads[MaxWorkers];
  unsigned count, running;
  bool closed;
  UInt64 accepted, finished;
  BlockBarrier barrier;

  static void work(void *arg, wait_result_t) {
    auto *q = static_cast<BlockIOQueue *>(arg);
    IOLockLock(q->lock);
    for (;;) {
      while (!q->head || (Ordered && q->head->ticket != q->finished + 1) ||
             (!Ordered && !q->barrier.canStart(q->head->ticket))) {
        if (q->closed && !q->head) {
          --q->running;
          IOLockWakeup(q->lock, &q->running, false);
          IOLockUnlock(q->lock);
          return;
        }
        IOLockSleep(q->lock, &q->head, THREAD_UNINT);
      }
      Request *r = q->head;
      q->head = r->next;
      if (!q->head) q->tail = nullptr;
      if (!Ordered) q->barrier.startRequest();
      IOLockUnlock(q->lock);
      r->result = r->device->transfer(r->buffer, r->block, r->count, r->start);
      IOLockLock(q->lock);
      if (Ordered) {
        ++q->finished;
        IOLockWakeup(q->lock, &q->head, false);
      } else {
        q->barrier.finishRequest();
        if (q->barrier.waiting) IOLockWakeup(q->lock, &q->barrier, false);
      }
      r->next = nullptr;
      if (q->doneTail) q->doneTail->next = r;
      else {
        q->doneHead = r;
        thread_call_enter(q->delivery);
      }
      q->doneTail = r;
    }
  }

  static void deliver(thread_call_param_t arg, thread_call_param_t) {
    auto *q = static_cast<BlockIOQueue *>(arg);
    IOLockLock(q->lock);
    Request *r = q->doneHead;
    q->doneHead = r->next;
    if (q->doneHead) thread_call_enter(q->delivery);
    else q->doneTail = nullptr;
    Device *device = r->device;
    IOMemoryDescriptor *buffer = r->buffer;
    IOStorageCompletion completion = r->completion;
    BlockIOResult result = r->result;
    bool reserved = r->reserved;
    if (reserved) {
      r->next = q->unused;
      q->unused = r;
    }
    IOLockUnlock(q->lock);
    if (!reserved) IOFree(r, sizeof(Request));
    // A quarantined direct DMA retains the buffer and withholds completion:
    // the controller may still own the wired pages.
    if (!result.dmaHeld) {
      completion.action(completion.target, completion.parameter, result.status, result.bytes);
      buffer->release();
    }
    device->release();
  }

public:
  unsigned start(unsigned wanted, const char *name) {
    if (!(lock = IOLockAlloc())) return 0;
    pool = static_cast<Request *>(IOMallocZero(Reserve * sizeof(Request)));
    delivery = thread_call_allocate_with_priority(deliver, this, THREAD_CALL_PRIORITY_KERNEL);
    if (!pool || !delivery) return 0;
    for (unsigned i = 0; i < Reserve; ++i) {
      pool[i].reserved = true;
      pool[i].next = unused;
      unused = &pool[i];
    }
    IOLockLock(lock);
    while (count < wanted && count < MaxWorkers) {
      thread_t th;
      if (kernel_thread_start(work, this, &th) != KERN_SUCCESS) break;
      thread_set_thread_name(th, name);
      threads[count++] = th;
      ++running;
    }
    IOLockUnlock(lock);
    return count;
  }

  IOReturn submit(Device *device, IOMemoryDescriptor *buffer, UInt64 block, UInt64 blocks,
                  const IOStorageCompletion &completion, UInt64 start) {
    if (!lock) return kIOReturnNotReady;
    IOLockLock(lock);
    Request *r = unused;
    if (r) unused = r->next;
    else {
      IOLockUnlock(lock);
      r = static_cast<Request *>(IOMalloc(sizeof(Request)));
      if (!r) return kIOReturnNoMemory;
      r->reserved = false;
      IOLockLock(lock);
    }
    if (closed || !running) {
      const bool reserved = r->reserved;
      if (reserved) { r->next = unused; unused = r; }
      IOLockUnlock(lock);
      if (!reserved) IOFree(r, sizeof(Request));
      return kIOReturnNotReady;
    }
    device->retain();
    buffer->retain();
    r->device = device;
    r->buffer = buffer;
    r->completion = completion;
    r->block = block;
    r->count = blocks;
    r->start = start;
    r->ticket = Ordered ? ++accepted : barrier.assignSeq();
    r->next = nullptr;
    if (tail) tail->next = r;
    else head = r;
    tail = r;
    IOLockWakeup(lock, &head, !Ordered);
    IOLockUnlock(lock);
    return kIOReturnSuccess;
  }

  // Drain all previously accepted I/O and hold subsequent I/O until endBarrier().
  bool beginBarrier() {
    if (!lock) return false;
    if (Ordered) return beginOrdered();
    IOLockLock(lock);
    if (closed || !running) { IOLockUnlock(lock); return false; }
    const uint64_t ticket = barrier.takeTicket();
    while (!barrier.tryEnter(ticket, head != nullptr, head ? head->ticket : 0)) {
      IOLockSleep(lock, &barrier, THREAD_UNINT);
    }
    IOLockUnlock(lock);
    return true;
  }

  void endBarrier() {
    if (Ordered) { endOrdered(); return; }
    IOLockLock(lock);
    barrier.leave();
    IOLockWakeup(lock, &head, false);
    IOLockWakeup(lock, &barrier, false);
    IOLockUnlock(lock);
  }

  // Serialize an operation such as a flush or trim with asynchronous I/O.
  bool beginOrdered() {
    if (!Ordered) return beginBarrier();
    if (!lock) return false;
    IOLockLock(lock);
    if (closed || !running) { IOLockUnlock(lock); return false; }
    UInt64 ticket = ++accepted;
    while (ticket != finished + 1) IOLockSleep(lock, &head, THREAD_UNINT);
    IOLockUnlock(lock);
    return true;
  }

  void endOrdered() {
    if (!Ordered) { endBarrier(); return; }
    IOLockLock(lock);
    ++finished;
    IOLockWakeup(lock, &head, false);
    IOLockUnlock(lock);
  }

  void stop() {
    if (!lock) return;
    IOLockLock(lock);
    closed = true;
    IOLockWakeup(lock, &head, false);
    while (running) IOLockSleep(lock, &running, THREAD_UNINT);
    IOLockUnlock(lock);
  }

  // The device owns the queue and each accepted request retains its device
  // through delivery. Calling this from the final release is therefore safe.
  void destroy() {
    stop();
    for (unsigned i = 0; i < count; ++i) thread_deallocate(threads[i]);
    if (delivery) thread_call_free(delivery);
    if (pool) IOFree(pool, Reserve * sizeof(Request));
    if (lock) IOLockFree(lock);
  }
};
}
