// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <vector>
#include "DisplayHold.h"
#include "GopCompose.h"

namespace {
struct WaitModel {
  bool globalFencesRead = false;
  std::vector<uint32_t> armedDeadlines;
  std::vector<uint32_t> waitedFences;
  bool retired = true;

  void run(const gopcompose::Job &job, const DisplayHoldTracker &tracker, bool forceTimeout)
  {
    gopcompose::HoldFenceCover cover{};
    if (job.holdWatermark) {
      if (forceTimeout) {
        retired = false;
      } else {
        DisplayHoldFence fences[kDisplayHoldMaxRings]{};
        uint32_t count = 0;
        tracker.collectFences(job.holdWatermark, fences, &count);
        for (uint32_t i = 0; i < count; ++i) {
          const uint32_t seq = static_cast<uint32_t>(fences[i].seqno);
          if (!seq) continue;
          armedDeadlines.push_back(seq);
          waitedFences.push_back(seq);
          cover.noteWaited(fences[i].ring, seq);
        }
      }
    }
    if (cover.needsFence(job, retired)) {
      globalFencesRead = true;
      armedDeadlines.push_back(job.fence);
      waitedFences.push_back(job.fence);
    }
  }
};
}  // namespace

int main()
{
  // 1. mergeJobs() / offer() retain max(holdWatermark).
  {
    gopcompose::Slot slot;
    gopcompose::Job displaced;
    gopcompose::Job j1;
    j1.kind = gopcompose::Job::kFull;
    j1.holdWatermark = 9;
    j1.content = 1;
    assert(gopcompose::offer(slot, j1, &displaced) == gopcompose::Offer::Taken);

    gopcompose::Job j2;
    j2.kind = gopcompose::Job::kFull;
    j2.holdWatermark = 4;
    j2.content = 2;
    assert(gopcompose::offer(slot, j2, &displaced) == gopcompose::Offer::Merged);
    assert(slot.job.holdWatermark == 9);

    gopcompose::Job j3;
    j3.kind = gopcompose::Job::kFull;
    j3.holdWatermark = 14;
    j3.content = 3;
    assert(gopcompose::offer(slot, j3, &displaced) == gopcompose::Offer::Merged);
    assert(slot.job.holdWatermark == 14);
  }

  // 2. Active hold watermark skips global fences, waits per-ring fences, and arms deadlines on each.
  {
    DisplayHoldTracker dh;
    const void *ws = reinterpret_cast<const void *>(0x101);
    const uint64_t t1 = dh.take(ws, 88);
    dh.noteSubmit(88, 0, 220);
    dh.noteSubmit(88, 1, 7);
    assert(dh.end(ws, 88, t1));

    const uint64_t t2 = dh.take(ws, 88);
    const auto snap = dh.snapshot();
    assert(snap.watermark == t2);

    gopcompose::Job job;
    job.kind = gopcompose::Job::kFull;
    job.holdWatermark = snap.watermark;
    job.fenced = false;
    assert(dh.end(ws, 88, t2));
    assert(dh.drained(job.holdWatermark));

    WaitModel m;
    m.run(job, dh, false);
    assert(!m.globalFencesRead);
    assert(m.armedDeadlines.size() == 2 && m.armedDeadlines[0] == 220 && m.armedDeadlines[1] == 7);
    assert(m.waitedFences.size() == 2 && m.waitedFences[0] == 220 && m.waitedFences[1] == 7);
    assert(m.retired);
  }

  // 3. watermark == 0 preserves main global fence path.
  {
    DisplayHoldTracker dh;
    const auto snap = dh.snapshot();
    assert(snap.watermark == 0);
    gopcompose::Job job;
    job.kind = gopcompose::Job::kFull;
    job.holdWatermark = 0;
    job.fenced = true;
    job.fence = 55;
    WaitModel m;
    m.run(job, dh, false);
    assert(m.globalFencesRead);
    assert(m.waitedFences.size() == 1 && m.waitedFences[0] == 55);
  }

  // 4. Full 32-slot client keeps active watermark; timeout prevents unheld flip.
  {
    DisplayHoldTracker dh;
    const void *ws = reinterpret_cast<const void *>(0x202);
    for (uint32_t i = 0; i < kDisplayHoldCapacityPerClient; ++i)
      assert(dh.take(ws, 88) != 0);
    assert(dh.take(ws, 88) == 0);
    const auto snap = dh.snapshot();
    assert(snap.watermark != 0);
    gopcompose::Job job;
    job.holdWatermark = snap.watermark;
    WaitModel m;
    m.run(job, dh, true);
    assert(!m.retired);
  }

  // 5. Admission-time SwapSyncTable capture isolates Frame N from Frame N+1's newer DisplayHold ticket
  //    when program_hardware_gated() runs after Frame N+1 has already opened a new hold.
  {
    DisplayHoldTracker dh;
    gopcompose::SwapSyncTable table;
    const void *ws = reinterpret_cast<const void *>(0x303);

    // Frame N takes ticket tN, calls swap_submit(1304104), submits fence 5409774, and ends tN.
    const uint64_t tN = dh.take(ws, 88);
    assert(tN != 0);
    const auto snapN = dh.snapshot();
    assert(snapN.watermark == tN);
    table.record(1304104, snapN.watermark, false, 0);
    dh.noteSubmit(88, 0, 5409774);
    assert(dh.end(ws, 88, tN));

    // Before Frame N reaches program_hardware_gated(), Frame N+1 takes ticket tN1 and opens a hold.
    const uint64_t tN1 = dh.take(ws, 88);
    assert(tN1 > tN);
    assert(dh.snapshot().watermark == tN1);
    table.record(1304106, tN1, false, 0);

    // Frame N programs late: taking from SwapSyncTable yields tN (already drained), NOT tN1.
    gopcompose::SwapSync syncN{};
    assert(table.take(1304104, &syncN));
    assert(syncN.holdWatermark == tN && !syncN.fenced);
    assert(dh.drained(syncN.holdWatermark));

    gopcompose::Job jobN;
    jobN.kind = gopcompose::Job::kFull;
    jobN.holdWatermark = syncN.holdWatermark;
    WaitModel mN;
    mN.run(jobN, dh, false);
    assert(!mN.globalFencesRead);
    assert(mN.waitedFences.size() == 1 && mN.waitedFences[0] == 5409774);
    assert(mN.retired);

    // Single-use consumption: a second take for the same swapID fails cleanly.
    gopcompose::SwapSync again{};
    assert(!table.take(1304104, &again));

    // Frame N+1 still consumes its own ticket tN1 intact.
    gopcompose::SwapSync syncN1{};
    assert(table.take(1304106, &syncN1));
    assert(syncN1.holdWatermark == tN1 && !syncN1.fenced);
  }

  // 6. Admission-time fence capture isolates a non-hold Frame N when Frame N+1 later opens a hold.
  {
    DisplayHoldTracker dh;
    gopcompose::SwapSyncTable table;
    const void *ws = reinterpret_cast<const void *>(0x404);

    // Frame N has no active hold at swap_submit -> records GPU fence 100.
    assert(dh.snapshot().watermark == 0);
    table.record(200, 0, true, 100);

    // Frame N+1 opens a hold before Frame N programs.
    const uint64_t tN1 = dh.take(ws, 88);
    assert(dh.snapshot().watermark == tN1);

    gopcompose::SwapSync syncN{};
    assert(table.take(200, &syncN));
    assert(syncN.holdWatermark == 0 && syncN.fenced && syncN.fence == 100);
  }

  // 7. Failed swap_submit cancels its recorded entry without disturbing a colliding newer swapID.
  {
    gopcompose::SwapSyncTable table;
    table.record(17, 50, false, 0);
    table.cancel(17);
    gopcompose::SwapSync out{};
    assert(!table.take(17, &out));

    // Slot collision: swap 17 + 16 overwrote slot (17 & 15); cancel(17) must leave swap 33 intact.
    table.record(17, 50, false, 0);
    table.record(33, 60, false, 0);
    table.cancel(17);
    assert(!table.take(17, &out));
    assert(table.take(33, &out));
    assert(out.holdWatermark == 60);

    // swapID == 0 is ignored and reset() clears all entries.
    table.record(0, 99, true, 77);
    assert(!table.take(0, &out));
    table.record(40, 0, true, 12);
    table.reset();
    assert(!table.take(40, &out));
  }

  // 8. Abandoned ticket captured at swap_submit drains cleanly without stalling on Frame N+1.
  {
    DisplayHoldTracker dh;
    gopcompose::SwapSyncTable table;
    const void *ws = reinterpret_cast<const void *>(0x505);

    const uint64_t tN = dh.take(ws, 88);
    table.record(300, tN, false, 0);
    assert(dh.abandon(ws, tN));

    const uint64_t tN1 = dh.take(ws, 88);
    assert(tN1 > tN);
    assert(!dh.drained(tN1));

    gopcompose::SwapSync syncN{};
    assert(table.take(300, &syncN));
    assert(syncN.holdWatermark == tN);
    assert(dh.drained(syncN.holdWatermark));

    gopcompose::Job jobN;
    jobN.kind = gopcompose::Job::kFull;
    jobN.holdWatermark = syncN.holdWatermark;
    WaitModel mN;
    mN.run(jobN, dh, false);
    assert(mN.waitedFences.empty());
    assert(mN.retired);
  }

  // 9. Merged job (older held + newer non-hold fenced) waits for BOTH the hold's fences and newer.fence.
  {
    DisplayHoldTracker dh;
    const void *ws = reinterpret_cast<const void *>(0x606);
    const uint64_t tOld = dh.take(ws, 88);
    dh.noteSubmit(88, 0, 500);
    assert(dh.end(ws, 88, tOld));

    gopcompose::Job older;
    older.kind = gopcompose::Job::kFull;
    older.holdWatermark = tOld;
    older.fenced = false;
    older.content = 1;

    gopcompose::Job newer;
    newer.kind = gopcompose::Job::kFull;
    newer.holdWatermark = 0;
    newer.fenced = true;
    newer.fence = 505;
    newer.content = 2;

    gopcompose::Slot slot;
    gopcompose::Job displaced;
    assert(gopcompose::offer(slot, older, &displaced) == gopcompose::Offer::Taken);
    assert(gopcompose::offer(slot, newer, &displaced) == gopcompose::Offer::Merged);
    assert(slot.job.holdWatermark == tOld && slot.job.fenced && slot.job.fence == 505);

    WaitModel m;
    m.run(slot.job, dh, false);
    assert(m.globalFencesRead);
    assert(m.waitedFences.size() == 2 && m.waitedFences[0] == 500 && m.waitedFences[1] == 505);
    assert(m.armedDeadlines.size() == 2 && m.armedDeadlines[0] == 500 && m.armedDeadlines[1] == 505);
    assert(m.retired);

    // If newer.fence is already covered by the hold's ring-0 fence, do not wait twice.
    gopcompose::Job coveredNewer = newer;
    coveredNewer.fence = 500;
    const gopcompose::Job mergedCovered = gopcompose::mergeJobs(older, coveredNewer);
    WaitModel mCovered;
    mCovered.run(mergedCovered, dh, false);
    assert(!mCovered.globalFencesRead);
    assert(mCovered.waitedFences.size() == 1 && mCovered.waitedFences[0] == 500);

    // Merged job where hold times out: HoldFenceCover::needsFence(job, false) suppresses waiting on job.fence.
    WaitModel mTimeout;
    mTimeout.run(slot.job, dh, true);
    assert(!mTimeout.retired);
    assert(!mTimeout.globalFencesRead);
    assert(mTimeout.waitedFences.empty());

    // Merged job where older hold was abandoned (0 fences) + newer fenced: still waits on newer.fence.
    DisplayHoldTracker dhAband;
    const uint64_t tAband = dhAband.take(ws, 88);
    assert(dhAband.abandon(ws, tAband));
    gopcompose::Job abandOlder = older;
    abandOlder.holdWatermark = tAband;
    const gopcompose::Job mergedAband = gopcompose::mergeJobs(abandOlder, newer);
    WaitModel mAband;
    mAband.run(mergedAband, dhAband, false);
    assert(mAband.globalFencesRead);
    assert(mAband.waitedFences.size() == 1 && mAband.waitedFences[0] == 505);

    // Merged job where older fenced (500) + newer held (ring-0 fence 505): ring-0 505 covers 500.
    const uint64_t tNew = dh.take(ws, 88);
    dh.noteSubmit(88, 0, 505);
    assert(dh.end(ws, 88, tNew));
    gopcompose::Job oldFenced;
    oldFenced.kind = gopcompose::Job::kFull;
    oldFenced.fenced = true;
    oldFenced.fence = 500;
    gopcompose::Job newHeld;
    newHeld.kind = gopcompose::Job::kFull;
    newHeld.holdWatermark = tNew;
    const gopcompose::Job mergedOldFenced = gopcompose::mergeJobs(oldFenced, newHeld);
    WaitModel mOldFenced;
    mOldFenced.run(mergedOldFenced, dh, false);
    assert(!mOldFenced.globalFencesRead);
    assert(mOldFenced.waitedFences.size() == 1 && mOldFenced.waitedFences[0] == 505);
  }

  // 10. Empty sync record (holdWatermark == 0 && !fenced) is ignored and never clobbers a colliding slot.
  {
    gopcompose::SwapSyncTable table;
    table.record(416, 77, false, 0);
    table.record(400, 0, false, 0);   // collides on (400 & 15) == (416 & 15) == 0
    gopcompose::SwapSync out{};
    assert(!table.take(400, &out));
    assert(table.take(416, &out) && out.holdWatermark == 77);
  }

  std::printf("display display-hold host tests passed\n");
  return 0;
}
