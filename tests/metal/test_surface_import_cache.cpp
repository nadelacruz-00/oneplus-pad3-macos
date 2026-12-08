// SPDX-License-Identifier: MIT
// Host unit tests for SurfaceImportCache (render-server idle-grace IOSurface import cache).
#include "SurfaceImportCache.h"

#include <cassert>
#include <cstdio>
#include <vector>

namespace {

struct FakeSurface {
    uint64_t id;
    int64_t retainCount;
};

using Cache = SurfaceImportCache<int, FakeSurface *>;

void testRenderServerSwapchainSurvivesGraceWindow() {
    Cache cache;
    constexpr uint64_t k16MiB = 16ULL << 20;
    // Simulate a 3-buffer 16 MiB client swapchain rotating at 60 Hz (16,667 us/frame) for 3.0 s
    // (180 frames, exceeding kSurfaceImportGraceUs = 2.0 s) inside WindowServer: CoreAnimation
    // retains only the presented surface (rc = 2); the other two drop to rc = 1 between flips.
    FakeSurface s[3] = {{0x1c, 2}, {0x58, 2}, {0x59, 2}};
    SurfaceImportKey k[3] = {{0x1c, 0x13a08c000ULL, k16MiB},
                             {0x58, 0x142094000ULL, k16MiB},
                             {0x59, 0x140d3c000ULL, k16MiB}};
    auto rc = [](FakeSurface *f) { return f->retainCount; };

    uint64_t now = 1000000ULL;
    std::vector<int> gone;
    for (int frame = 0; frame < 180; ++frame) {
        int cur = frame % 3;
        for (int j = 0; j < 3; ++j) s[j].retainCount = (j == cur) ? 2 : 1;
        // Render-server touch() never prunes synchronously on ws_main_thread.
        cache.touch(k[cur], 100 + cur, &s[cur], gone);
        assert(gone.empty());
        // Command-buffer completion 4 ms later marks orphans and prunes only after 2 s idle.
        cache.prune(now + 4000ULL, kSurfaceImportGraceUs, false, rc, gone);
        assert(gone.empty());
        now += 16667ULL;
    }
    assert(cache.size() == 3);

    // Client closes the window: all 3 surfaces drop to rc = 1.
    for (int j = 0; j < 3; ++j) s[j].retainCount = 1;
    // First prune after close marks the newest surface (previously live at rc = 2) with
    // orphanSinceUs = tClose; the older 2 were already marked during the last 2 frames.
    const uint64_t tClose = now;
    cache.prune(tClose, kSurfaceImportGraceUs, false, rc, gone);
    assert(gone.empty());
    assert(cache.size() == 3);

    // 1 us before the newest surface hits 2 s orphaned: the older 2 have expired, newest survives.
    cache.prune(tClose + kSurfaceImportGraceUs - 1, kSurfaceImportGraceUs, false, rc, gone);
    assert(cache.size() == 1 && gone.size() == 2);

    // At exactly tClose + 2 s: newest surface is reclaimed too.
    cache.prune(tClose + kSurfaceImportGraceUs, kSurfaceImportGraceUs, false, rc, gone);
    assert(cache.size() == 0 && gone.size() == 3);
}

void testTouchResetsOrphanTimerWithoutInterveningLivePrune() {
    Cache cache;
    constexpr uint64_t k16MiB = 16ULL << 20;
    FakeSurface s = {0x99, 1};
    const SurfaceImportKey k = {0x99, 0x240000000ULL, k16MiB};
    auto rc = [](FakeSurface *f) { return f->retainCount; };
    std::vector<int> gone;

    // Entry becomes orphaned and is stamped at t0 = 100.
    cache.touch(k, 99, &s, gone);
    cache.prune(100ULL, kSurfaceImportGraceUs, false, rc, gone);
    assert(gone.empty() && cache.size() == 1);

    // Surface is briefly presented (touch() runs) and released back to rc = 1 before any prune()
    // observes rc > 1. touch() alone must clear orphanSinceUs so the entry is NOT evicted at
    // t0 + kSurfaceImportGraceUs.
    cache.touch(k, 99, &s, gone);
    assert(gone.empty() && cache.size() == 1);

    const uint64_t tRearm = 100ULL + kSurfaceImportGraceUs;
    cache.prune(tRearm, kSurfaceImportGraceUs, false, rc, gone);
    assert(gone.empty() && cache.size() == 1);

    // Survives until tRearm + kSurfaceImportGraceUs, then evicted on exact boundary.
    cache.prune(tRearm + kSurfaceImportGraceUs - 1, kSurfaceImportGraceUs, false, rc, gone);
    assert(gone.empty() && cache.size() == 1);
    cache.prune(tRearm + kSurfaceImportGraceUs, kSurfaceImportGraceUs, false, rc, gone);
    assert(gone.size() == 1 && gone[0] == 99 && cache.size() == 0);
}

void testStaticWindowColdWakeGetsFullGrace() {
    Cache cache;
    constexpr uint64_t k16MiB = 16ULL << 20;
    FakeSurface s = {0x42, 2};
    const SurfaceImportKey k = {0x42, 0x200000000ULL, k16MiB};
    auto rc = [](FakeSurface *f) { return f->retainCount; };
    std::vector<int> gone;

    // Window stays static (live, rc = 2) for 10 minutes with periodic 2 s trims.
    cache.touch(k, 42, &s, gone);
    cache.prune(600ULL * 1000000ULL, kSurfaceImportGraceUs, false, rc, gone);
    assert(gone.empty() && cache.size() == 1);

    // Window wakes up and swaps to another surface, dropping s to rc = 1 at t = 600 s + 16 ms.
    // orphanSinceUs must start NOW (not from t = 0), so s gets the full 2 s grace window.
    s.retainCount = 1;
    const uint64_t tOrphan = 600ULL * 1000000ULL + 16667ULL;
    cache.prune(tOrphan, kSurfaceImportGraceUs, false, rc, gone);
    assert(gone.empty() && cache.size() == 1);
    cache.prune(tOrphan + kSurfaceImportGraceUs - 1, kSurfaceImportGraceUs, false, rc, gone);
    assert(gone.empty() && cache.size() == 1);
    cache.prune(tOrphan + kSurfaceImportGraceUs, kSurfaceImportGraceUs, false, rc, gone);
    assert(gone.size() == 1 && gone[0] == 42 && cache.size() == 0);
}

void testLiveSurfaceRetainedAndMemoryPressureFlushesAll() {
    Cache cache;
    constexpr uint64_t k32MiB = 32ULL << 20;
    FakeSurface live[3] = {{4, 2}, {5, 2}, {7, 3}};
    auto rc = [](FakeSurface *f) { return f->retainCount; };
    std::vector<int> gone;
    for (int i = 0; i < 3; ++i) {
        cache.touch({live[i].id, 0x100000000ULL + uint64_t(i) * k32MiB, k32MiB}, i, &live[i],
                    gone);
    }
    uint64_t totalBytes = 0;
    cache.forEach([&](const SurfaceImportKey &key, const Cache::Entry &) { totalBytes += key.bytes; });
    assert(totalBytes == 3 * k32MiB);

    // Even after 10 minutes, externally retained surfaces are never evicted.
    cache.prune(600ULL * 1000000ULL, kSurfaceImportGraceUs, false, rc, gone);
    assert(gone.empty() && cache.size() == 3);

    // Memory pressure (forceAll = true) evicts every entry immediately.
    cache.prune(600ULL * 1000000ULL, kSurfaceImportGraceUs, true, rc, gone);
    assert(cache.size() == 0 && gone.size() == 3);
}

void testClientAndExplicitZeroGraceTrimEvictsImmediately() {
    Cache cache;
    constexpr uint64_t k4KiB = 4096;
    FakeSurface s1 = {10, 2}, s2 = {11, 2};
    auto rc = [](FakeSurface *f) { return f->retainCount; };
    std::vector<int> gone;
    cache.touch({10, 0x10000, k4KiB}, 1, &s1, gone);
    cache.touch({11, 0x20000, k4KiB}, 2, &s2, gone);
    s1.retainCount = 1;

    // Non-render-server completion (graceUs = 0, matching surface_import_host.mm::pending),
    // raised memory pressure (gImportPressureRaised), and explicit
    // native_bridge_metal_trim_surface_imports() evict orphaned s1 immediately.
    cache.prune(1001ULL, 0, false, rc, gone);
    assert(gone.size() == 1 && gone[0] == 1 && cache.size() == 1);

    s2.retainCount = 1;
    gone.clear();
    cache.prune(1002ULL, 0, false, rc, gone);
    assert(gone.size() == 1 && gone[0] == 2 && cache.size() == 0);
}

void testKeyReplacementMovesOldBufferOutOfLockAndZeroTimestampWorks() {
    Cache cache;
    FakeSurface s1 = {77, 1}, s2 = {77, 1};
    const SurfaceImportKey k = {77, 0x30000, 4096};
    auto rc = [](FakeSurface *f) { return f->retainCount; };
    std::vector<int> gone;

    cache.touch(k, 701, &s1, gone);
    assert(gone.empty());
    // Replacing an existing key's buffer moves the prior buffer into `gone` instead of dropping it inline.
    cache.touch(k, 702, &s2, gone);
    assert(gone.size() == 1 && gone[0] == 701 && cache.size() == 1);

    // Zero timestamp on first orphan observation still arms orphanSinceUs cleanly.
    gone.clear();
    cache.prune(0, kSurfaceImportGraceUs, false, rc, gone);
    assert(gone.empty() && cache.size() == 1);
    cache.prune(kSurfaceImportGraceUs + 1, kSurfaceImportGraceUs, false, rc, gone);
    assert(gone.size() == 1 && gone[0] == 702 && cache.size() == 0);
}

void testOrphanByteAndCountCapEvictsOldestPreservingLive() {
    Cache cache;
    constexpr uint64_t k32MiB = 32ULL << 20;
    // Simulate rapid window-resize churn creating 10 orphaned 32 MiB surfaces (320 MiB > 256 MiB cap)
    // alongside 2 live 64 MiB externally retained surfaces (rc = 2).
    FakeSurface orphans[10];
    FakeSurface live[2] = {{900, 2}, {901, 2}};
    auto rc = [](FakeSurface *f) { return f->retainCount; };
    std::vector<int> gone;

    for (int i = 0; i < 2; ++i) {
        cache.touch({live[i].id, 0x200000000ULL + uint64_t(i) * (64ULL << 20), 64ULL << 20},
                    900 + i, &live[i], gone);
    }
    for (int i = 0; i < 10; ++i) {
        orphans[i] = {uint64_t(100 + i), 1};
        cache.touch({orphans[i].id, 0x100000000ULL + uint64_t(i) * k32MiB, k32MiB},
                    100 + i, &orphans[i], gone);
        // Stagger orphanSinceUs so 100 is oldest (t=1000) and 109 is newest (t=10000).
        std::vector<int> stepGone;
        cache.prune(uint64_t(i + 1) * 1000ULL, kSurfaceImportGraceUs, false, rc, stepGone,
                    1024ULL << 20, 128);
        assert(stepGone.empty());
    }
    assert(cache.size() == 12);

    // Enforcing default 256 MiB orphan byte cap (8 x 32 MiB) evicts the 2 oldest orphans (100, 101)
    // while keeping all 8 newer orphans and both live 64 MiB surfaces intact.
    cache.prune(20000ULL, kSurfaceImportGraceUs, false, rc, gone);
    assert(gone.size() == 2 && gone[0] == 100 && gone[1] == 101);
    assert(cache.size() == 10);

    // Enforcing an explicit count cap of 3 orphans evicts the next 5 oldest orphans (102..106)
    // and still preserves both live surfaces (total remaining = 3 orphans + 2 live = 5).
    gone.clear();
    cache.prune(21000ULL, kSurfaceImportGraceUs, false, rc, gone, kSurfaceImportMaxOrphanBytes, 3);
    assert(gone.size() == 5 && gone[0] == 102 && gone[4] == 106);
    assert(cache.size() == 5);
}

}  // namespace

int main() {
    testRenderServerSwapchainSurvivesGraceWindow();
    testTouchResetsOrphanTimerWithoutInterveningLivePrune();
    testStaticWindowColdWakeGetsFullGrace();
    testLiveSurfaceRetainedAndMemoryPressureFlushesAll();
    testClientAndExplicitZeroGraceTrimEvictsImmediately();
    testKeyReplacementMovesOldBufferOutOfLockAndZeroTimestampWorks();
    testOrphanByteAndCountCapEvictsOldestPreservingLive();
    std::printf("PASS: metal-surface-import-cache (swapchain 3s grace, touch reset, cold wake, live/pressure, zero-grace, replacement, orphan budget)\n");
    return 0;
}
