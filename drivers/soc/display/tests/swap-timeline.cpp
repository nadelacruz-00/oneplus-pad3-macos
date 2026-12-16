// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "SwapChainTimeline.h"

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <thread>

#define CHECK(cond)                                                                                    \
    do {                                                                                               \
        if (!(cond)) {                                                                                 \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                       \
            std::abort();                                                                              \
        }                                                                                              \
    } while (0)

namespace {

using namespace gopswap;

constexpr uint64_t kVblank120HzNs = 8333333ULL;

void testTripleBuffered()
{
    SwapChainTimeline tl;
    uint32_t drawableSwap[3] = {0, 0, 0};

    const uint32_t skyLightOptions[] = {
        kSwapWaitBufferReleased,
        kSwapWaitNonBlocking | kSwapWaitBufferReleased,
        kSwapWaitCompleted,
        kSwapWaitNonBlocking | kSwapWaitCompleted,
        kSwapWaitAllCompleted,
        kSwapWaitNonBlocking | kSwapWaitAllCompleted,
        kSwapWaitForVblank,
        kSwapWaitNonBlocking | kSwapWaitForVblank,
        kSwapWaitForVblank | kSwapWaitCompleted,
        kSwapWaitNonBlocking | kSwapWaitForVblank | kSwapWaitAllCompleted,
    };

    uint64_t nowNs = 100000000ULL;
    for (uint32_t frame = 1; frame <= 1200; ++frame) {
        const uint32_t slot = frame % 3u;
        const uint32_t prevSwapOnSlot = drawableSwap[slot];

        if (prevSwapOnSlot != 0) {
            for (uint32_t opt : skyLightOptions) {
                const auto d = tl.evaluate(prevSwapOnSlot, opt, 0, tl.vblankCount, /*queueActive=*/true);
                CHECK(d.verdict == WaitVerdict::CompleteNow);
            }
        }

        tl.noteSubmit(frame);
        drawableSwap[slot] = frame;

        for (uint32_t baseMode : {kSwapWaitBufferReleased, kSwapWaitCompleted, kSwapWaitAllCompleted, kSwapWaitForVblank}) {
            const auto nb = tl.evaluate(frame, kSwapWaitNonBlocking | baseMode, 0, tl.vblankCount, /*queueActive=*/true);
            CHECK(nb.verdict == WaitVerdict::NonBlockingBusy);

            const auto blk = tl.evaluate(frame, baseMode, 0, tl.vblankCount, /*queueActive=*/true);
            CHECK(blk.verdict == WaitVerdict::BlockForRetirement);
            CHECK(blk.waitBudgetNs == 0);   // timeout 0: no deadline, as the family
            // The caller's deadline passing first is a timeout, never a completion of a swap that has not latched.
            CHECK(tl.evaluate(frame, baseMode, 0, tl.vblankCount, /*queueActive=*/true, /*deadlinePassed=*/true).verdict ==
                  WaitVerdict::TimedOut);
        }

        nowNs += kVblank120HzNs;
        tl.noteVblank(frame, nowNs);
        if (frame >= 2) {
            tl.noteFinished(frame - 1, nowNs);
            CHECK(tl.lastVblankTimestampNs == nowNs);
            CHECK(tl.vblankCount == frame);
            CHECK(tl.outstandingCount == 1);
        }
    }

    nowNs += kVblank120HzNs;
    tl.noteVblank(1201, nowNs);
    tl.noteFinished(1200, nowNs);
    for (uint32_t opt : skyLightOptions) {
        const auto d = tl.evaluate(1200, opt, 0, tl.vblankCount - 1, /*queueActive=*/false);
        CHECK(d.verdict == WaitVerdict::CompleteNow);
    }
}

// #263: a cursor swap the family put at the head of its queue completes before the desktop frame submitted earlier. The frame's
// buffer is still to be shown, so waiting on it (or on everything) must not return until the frame itself completed.
void testCompletionOutOfSubmissionOrder()
{
    SwapChainTimeline tl;
    tl.noteSubmit(10u);   // desktop frame, waits for its commit
    tl.noteSubmit(11u);   // cursor move, programmed first
    tl.noteFinished(11u, 1000ULL);
    CHECK(tl.evaluate(11u, kSwapWaitNonBlocking | kSwapWaitCompleted, 0, 0, true).verdict == WaitVerdict::CompleteNow);
    CHECK(tl.evaluate(10u, kSwapWaitNonBlocking | kSwapWaitCompleted, 0, 0, true).verdict == WaitVerdict::NonBlockingBusy);
    CHECK(tl.evaluate(10u, kSwapWaitBufferReleased, 0, 0, true).verdict == WaitVerdict::BlockForRetirement);
    // Nothing queued any more, yet 10 waits for its latch in flight: not idle.
    CHECK(tl.evaluate(10u, kSwapWaitCompleted, 0, 0, /*queueActive=*/false).verdict == WaitVerdict::BlockForRetirement);
    CHECK(tl.evaluate(0u, kSwapWaitNonBlocking | kSwapWaitAllCompleted, 0, 0, false).verdict == WaitVerdict::NonBlockingBusy);
    tl.noteFinished(10u, 2000ULL);
    CHECK(tl.evaluate(10u, kSwapWaitCompleted, 0, 0, false).verdict == WaitVerdict::CompleteNow);
    CHECK(tl.evaluate(0u, kSwapWaitAllCompleted, 0, 0, false).verdict == WaitVerdict::CompleteNow);
    CHECK(tl.reconciled == 0 && tl.outstandingCount == 0);
}

void testWraparoundAndRollback()
{
    SwapChainTimeline tl;
    tl.noteSubmit(0xfffffffdu);
    tl.noteFinished(0xfffffffdu, 1000ULL);
    tl.noteSubmit(0xfffffffeu);
    tl.noteFinished(0xfffffffeu, 2000ULL);
    tl.noteSubmit(0xffffffffu);
    tl.noteSubmit(1u);

    CHECK(tl.evaluate(0xfffffffdu, kSwapWaitNonBlocking | kSwapWaitCompleted, 0, 0, true).verdict == WaitVerdict::CompleteNow);
    CHECK(tl.evaluate(0xfffffffeu, kSwapWaitNonBlocking | kSwapWaitBufferReleased, 0, 0, true).verdict ==
          WaitVerdict::CompleteNow);
    CHECK(tl.evaluate(0xffffffffu, kSwapWaitNonBlocking | kSwapWaitCompleted, 0, 0, true).verdict ==
          WaitVerdict::NonBlockingBusy);
    CHECK(tl.evaluate(1u, kSwapWaitCompleted, 100, 0, true).verdict == WaitVerdict::BlockForRetirement);

    tl.noteFinished(1u, 3000ULL);
    CHECK(tl.evaluate(1u, kSwapWaitNonBlocking | kSwapWaitForVblank, 0, 0, true).verdict == WaitVerdict::CompleteNow);
    CHECK(tl.evaluate(0xffffffffu, kSwapWaitNonBlocking | kSwapWaitCompleted, 0, 0, true).verdict ==
          WaitVerdict::NonBlockingBusy);
    tl.noteFinished(0xffffffffu, 4000ULL);
    CHECK(tl.evaluate(0xffffffffu, kSwapWaitCompleted, 0, 0, true).verdict == WaitVerdict::CompleteNow);
    CHECK(tl.evaluate(2u, kSwapWaitCompleted, 0, 0, /*queueActive=*/false).verdict == WaitVerdict::CompleteNow);

    const uint32_t prevSub = tl.submittedSwapID;
    const bool prevHad = tl.hasSubmitted;
    tl.noteSubmit(2u);
    CHECK(tl.submittedSwapID == 2u && tl.isOutstanding(2u));
    tl.rollbackSubmit(2u, prevSub, prevHad);
    CHECK(tl.submittedSwapID == 1u && !tl.isOutstanding(2u));

    tl.noteSubmit(2u);
    tl.noteSubmit(3u);
    tl.rollbackSubmit(2u, 1u, true);
    CHECK(tl.submittedSwapID == 3u && tl.isOutstanding(3u) && !tl.isOutstanding(2u));
}

void testAbortEvictionAndIdleReconciliation()
{
    SwapChainTimeline tl;
    tl.noteSubmit(11u);
    tl.noteSubmit(12u);
    tl.noteSubmit(13u);
    tl.noteFinished(12u);   // aborted from the middle: 11 and 13 still busy
    CHECK(tl.evaluate(12u, kSwapWaitCompleted, 0, 0, true).verdict == WaitVerdict::CompleteNow);
    CHECK(tl.evaluate(11u, kSwapWaitNonBlocking | kSwapWaitCompleted, 0, 0, true).verdict == WaitVerdict::NonBlockingBusy);
    CHECK(tl.evaluate(13u, kSwapWaitNonBlocking | kSwapWaitCompleted, 0, 0, true).verdict == WaitVerdict::NonBlockingBusy);

    // Queues drained with two still outstanding: they finished unseen, and the count says so.
    tl.reconcileIdleQueue();
    CHECK(tl.reconciled == 2 && tl.outstandingCount == 0);
    CHECK(tl.evaluate(11u, kSwapWaitCompleted, 0, 0, false).verdict == WaitVerdict::CompleteNow);
    CHECK(tl.evaluate(0u, kSwapWaitAllCompleted, 0, 0, false).verdict == WaitVerdict::CompleteNow);

    tl.reset();
    for (uint32_t id = 1; id <= SwapChainTimeline::kOutstanding + 1; ++id)
        tl.noteSubmit(id);
    CHECK(tl.evicted == 1 && tl.outstandingCount == SwapChainTimeline::kOutstanding && !tl.isOutstanding(1u) &&
          tl.isOutstanding(2u) && tl.isOutstanding(SwapChainTimeline::kOutstanding + 1));
}

void testOptionsAndBudgetBounds()
{
    SwapChainTimeline tl;
    tl.noteSubmit(9u);
    tl.noteSubmit(10u);
    tl.noteFinished(9u, 50000ULL);

    for (uint32_t opt : {kSwapWaitPowerOn, kSwapWaitPowerOff,
                         kSwapWaitNonBlocking | kSwapWaitPowerOn,
                         kSwapWaitNonBlocking | kSwapWaitPowerOff}) {
        CHECK(tl.evaluate(0u, opt, 5000, 0, true).verdict == WaitVerdict::DelegatePowerState);
        CHECK(tl.evaluate(10u, opt, 5000, 0, true).verdict == WaitVerdict::DelegatePowerState);
    }

    // The caller's timeout in ms, never shortened; 0 is no deadline (IOMobileFramebufferLegacy::swap_wait_gated).
    const auto dDefault = tl.evaluate(10u, kSwapWaitCompleted, 0, 0, true);
    CHECK(dDefault.verdict == WaitVerdict::BlockForRetirement && dDefault.waitBudgetNs == 0);

    const auto dLong = tl.evaluate(10u, kSwapWaitCompleted, 5000, 0, true);
    CHECK(dLong.verdict == WaitVerdict::BlockForRetirement && dLong.waitBudgetNs == 5000000000ULL);

    const auto dShort = tl.evaluate(10u, kSwapWaitCompleted, 8, 0, true);
    CHECK(dShort.verdict == WaitVerdict::BlockForRetirement && dShort.waitBudgetNs == 8000000ULL);

    // Past the deadline: a swap still in flight, all-completed with a busy queue and a VBlank wait with none since entry time out.
    CHECK(tl.evaluate(10u, kSwapWaitCompleted, 8, 0, true, true).verdict == WaitVerdict::TimedOut);
    CHECK(tl.evaluate(0u, kSwapWaitAllCompleted, 8, 0, true, true).verdict == WaitVerdict::TimedOut);
    CHECK(tl.evaluate(0u, kSwapWaitForVblank, 8, tl.vblankCount, false, true).verdict == WaitVerdict::TimedOut);
    // ...but what already retired completes even then, and a non-blocking poll stays busy.
    CHECK(tl.evaluate(9u, kSwapWaitCompleted, 8, 0, true, true).verdict == WaitVerdict::CompleteNow);
    CHECK(tl.evaluate(10u, kSwapWaitNonBlocking | kSwapWaitCompleted, 8, 0, true, true).verdict == WaitVerdict::NonBlockingBusy);

    CHECK(tl.evaluate(0u, kSwapWaitNonBlocking | kSwapWaitAllCompleted, 0, 0, true).verdict ==
          WaitVerdict::NonBlockingBusy);
    CHECK(tl.evaluate(0u, kSwapWaitAllCompleted, 0, 0, true).verdict == WaitVerdict::BlockForRetirement);

    const uint64_t entryVbl = tl.vblankCount;
    CHECK(tl.evaluate(0u, kSwapWaitForVblank, 0, entryVbl, false).verdict == WaitVerdict::BlockForRetirement);
    tl.noteVblank(1, 58333333ULL);
    CHECK(tl.evaluate(0u, kSwapWaitForVblank, 0, entryVbl, false).verdict == WaitVerdict::CompleteNow);

    tl.noteFinished(10u, 58333333ULL);
    CHECK(tl.evaluate(0u, kSwapWaitNonBlocking | kSwapWaitAllCompleted, 0, entryVbl, false).verdict ==
          WaitVerdict::CompleteNow);
}

void testConcurrentInFlightWakeup()
{
    std::mutex lock;
    std::condition_variable cv;
    SwapChainTimeline tl;
    bool queueActive = true;

    tl.noteVblank(100, 800000000ULL);
    tl.noteSubmit(40u);
    tl.noteFinished(40u, 800000000ULL);
    tl.noteSubmit(41u);
    tl.noteSubmit(42u);

    uint64_t observedVblank = 0;
    uint64_t observedTsNs = 0;

    std::thread waiter([&] {
        std::unique_lock<std::mutex> g(lock);
        const uint64_t entryVbl = tl.vblankCount;
        std::chrono::steady_clock::time_point deadline;
        bool hasDeadline = false;
        for (;;) {
            const auto decision = tl.evaluate(42u, kSwapWaitForVblank | kSwapWaitCompleted, 0, entryVbl, queueActive);
            if (decision.verdict == WaitVerdict::CompleteNow) {
                observedVblank = decision.vblankCount;
                observedTsNs = decision.vblankTimestampNs;
                break;
            }
            CHECK(decision.verdict == WaitVerdict::BlockForRetirement);
            if (!hasDeadline) {
                deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);   // the test's own bound only
                hasDeadline = true;
            }
            if (cv.wait_until(g, deadline) == std::cv_status::timeout)
                break;
        }
    });

    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    {
        std::lock_guard<std::mutex> g(lock);
        tl.noteVblank(101, 808333333ULL);
        tl.noteFinished(41u, 808333333ULL);
    }
    cv.notify_all();

    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    {
        std::lock_guard<std::mutex> g(lock);
        tl.noteVblank(102, 816666666ULL);
        tl.noteFinished(42u, 816666666ULL);
        queueActive = false;
    }
    cv.notify_all();

    waiter.join();
    CHECK(observedVblank == 102ULL);
    CHECK(observedTsNs == 816666666ULL);
}

}  // namespace

int main()
{
    testTripleBuffered();
    testCompletionOutOfSubmissionOrder();
    testWraparoundAndRollback();
    testAbortEvictionAndIdleReconciliation();
    testOptionsAndBudgetBounds();
    testConcurrentInFlightWakeup();
    return 0;
}
