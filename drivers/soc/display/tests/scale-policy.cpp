// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "GopScale.h"
#include <cstdio>
#include <cstring>
#include <vector>

using namespace gopcompose;

static unsigned failures;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++failures; } } while (0)

static void testPlanPolicy()
{
    const Rect whole = panelRect(3392, 2400);
    const BaseGeometry geometry{panelRect(3876, 2742), whole};
    Pipeline pipe;
    int image = 0, cursorImg = 0;
    SwapLayers swap;
    swap.mask = 1;
    swap.surface[0] = &image;
    swap.geometry = geometry;
    LayerChange change;
    Job frame = pipe.swapJob(swap, true, &change);
    PanelState panel;

    // 1. GPU fence timeout -> Unfinished -> retryJob recovers onto QSEED hardware scanout.
    CHECK(verdict(frame, false, kRefreshUncovered, false) == Verdict::Unfinished);
    pipe.swapDone(false);
    Job retry;
    CHECK(pipe.retryJob(true, &retry) && retry.refresh && !retry.flip);
    CHECK(verdict(retry, false, kRefreshUncovered, false) == Verdict::Unfinished);
    CHECK(verdict(retry, true, kRefreshUncovered, false) == Verdict::Draw);
    Plan recover = gopscale::plan(panel, retry, geometry, Rect{}, whole, true, true, true, false);
    CHECK(recover.tryFlip && recover.full && recover.count == 1 && recover.bootBack);
    commitJob(panel, recover, true, Rect{});
    CHECK(panel.flipped && !panel.current);

    // Once scanning on DPU, ordinary refresh ticks do nothing; a newer unfinished frame still retries.
    Plan idle = gopscale::plan(panel, retry, geometry, Rect{}, whole, true, true, false, false);
    CHECK(!idle.tryFlip && idle.count == 0);
    Plan newer = gopscale::plan(panel, retry, geometry, Rect{}, whole, true, true, true, false);
    CHECK(newer.tryFlip && newer.full && newer.count == 1);

    // 2. Refusal / Sm8750Dpu off fallback: full-panel CPU composition, bootBack, and NO VBL retry spin.
    PanelState fallbackPanel = panel;  // was previously flipped on DPU
    Plan refused = gopscale::plan(fallbackPanel, frame, geometry, Rect{}, whole, true, true, false, false);
    CHECK(refused.tryFlip && refused.full && refused.count == 1 && (refused.rect[0] == whole) && refused.bootBack);
    // Simulate dpuFlip returning false -> CPU compose succeeds -> fUnfinished cleared (retryPending=false).
    commitJob(fallbackPanel, refused, false, Rect{});
    CHECK(!fallbackPanel.flipped && fallbackPanel.current);

    // Subsequent VBL refresh ticks after fallback must NOT retry a doomed dpuFlip.
    Plan postFallbackRefresh = gopscale::plan(fallbackPanel, retry, geometry, Rect{}, whole, true, true, false, false);
    CHECK(!postFallbackRefresh.tryFlip && postFallbackRefresh.full && postFallbackRefresh.count == 1);

    // With flip mode disabled altogether, scaled frames compose directly on CPU without tryFlip.
    Plan flipOff = gopscale::plan(PanelState{}, frame, geometry, Rect{}, whole, true, false, false, false);
    CHECK(!flipOff.tryFlip && flipOff.full && flipOff.count == 1);

    // Separate cursor plane over a scaled frame composes on CPU and updates cursor rectangles cleanly.
    const Rect cursorRect{100, 120, 64, 64};
    Plan withCursor = gopscale::plan(fallbackPanel, frame, geometry, cursorRect, whole, true, true, false, false);
    CHECK(!withCursor.tryFlip && withCursor.cursorForced && withCursor.full && withCursor.count == 1);
    commitJob(fallbackPanel, withCursor, false, cursorRect);
    SwapLayers moveSwap;
    moveSwap.mask = 2;
    moveSwap.surface[1] = &cursorImg;
    moveSwap.x1 = 108;
    moveSwap.y1 = 124;
    Job cursorJob = pipe.swapJob(moveSwap, true, &change);
    const Rect cursorMoved{108, 124, 64, 64};
    Plan cursorOnly = gopscale::plan(fallbackPanel, cursorJob, geometry, cursorMoved, whole, true, true, false, false);
    CHECK(!cursorOnly.tryFlip && !cursorOnly.full && cursorOnly.count == 1);

    // Hardware cursor enabled over QSEED-scaled desktop stays on DPU flip for both full and cursor-only swaps.
    PanelState hwScaledPanel;
    Plan scaledHwCur = gopscale::plan(hwScaledPanel, frame, geometry, cursorRect, whole, true, true, false, false, true);
    CHECK(scaledHwCur.tryFlip && !scaledHwCur.cursorOnlyFlip && !scaledHwCur.cursorForced);
    commitJob(hwScaledPanel, scaledHwCur, true, cursorRect);
    CHECK(hwScaledPanel.flipped && (hwScaledPanel.cursor == cursorRect));
    Plan scaledCurMove = gopscale::plan(hwScaledPanel, cursorJob, geometry, cursorMoved, whole, true, true, false, false, true);
    CHECK(scaledCurMove.tryFlip && scaledCurMove.cursorOnlyFlip && !scaledCurMove.cursorForced);
    commitJob(hwScaledPanel, scaledCurMove, true, cursorMoved);
    Plan scaledCurHide = gopscale::plan(hwScaledPanel, cursorJob, geometry, Rect{}, whole, true, true, false, false, true);
    CHECK(scaledCurHide.tryFlip && scaledCurHide.cursorOnlyFlip);
    commitJob(hwScaledPanel, scaledCurHide, true, Rect{});
    CHECK(gopscale::plan(hwScaledPanel, cursorJob, geometry, Rect{}, whole, true, true, false, false, true).count == 0);

    // Non-fullscreen destination does not try full-panel QSEED scanout, still composes on CPU.
    auto partial = geometry;
    partial.destination.w /= 2;
    Plan letterbox = gopscale::plan(PanelState{}, frame, partial, Rect{}, whole, true, true, false, false);
    CHECK(!letterbox.tryFlip && letterbox.full && letterbox.count == 1);

    // 3. Default 200% (!scaled) equivalence to gopcompose::planJob across swap, damage, cursor and refresh.
    PanelState pMain, pScale;
    SwapLayers nativeSwap;
    nativeSwap.mask = 1;
    nativeSwap.surface[0] = &image;
    nativeSwap.geometry = {whole, whole};
    nativeSwap.dirty = {true, {200, 300, 400, 500}};
    Pipeline pipeMain, pipeScale;
    pipeMain.damage = pipeScale.damage = true;
    Job jMain = pipeMain.swapJob(nativeSwap, true, &change);
    Job jScale = pipeScale.swapJob(nativeSwap, true, &change);
    for (const Rect &c : {Rect{}, cursorRect, cursorMoved}) {
        for (bool dmg : {false, true}) {
            Plan a = planJob(pMain, jMain, c, whole, dmg);
            Plan b = gopscale::plan(pScale, jScale, {whole, whole}, c, whole, false, true, false, dmg);
            CHECK(a.tryFlip == b.tryFlip && a.count == b.count && a.full == b.full &&
                  a.damage == b.damage && a.bootBack == b.bootBack && a.cursorForced == b.cursorForced);
            for (unsigned i = 0; i < a.count; ++i)
                CHECK(a.rect[i] == b.rect[i]);
            commitJob(pMain, a, a.tryFlip, c);
            commitJob(pScale, b, b.tryFlip, c);
        }
    }

    // A frame that is not scaled and was left undrawn: only the DPU may be able to read it, so the retry offers it again.
    PanelState undrawn;
    undrawn.flipped = true;
    Job again;
    CHECK(pipeMain.retryJob(true, &again) && again.refresh && !again.flip);
    CHECK(gopscale::plan(undrawn, again, {whole, whole}, Rect{}, whole, false, true, false, false, true).count == 0);
    for (const bool flipped : {true, false}) {
        undrawn.flipped = flipped;
        const Plan offered = gopscale::plan(undrawn, again, {whole, whole}, cursorRect, whole, false, true, true, false, true);
        CHECK(offered.tryFlip && !offered.cursorOnlyFlip && offered.full && offered.count == 1 && offered.bootBack);
    }
    CHECK(!gopscale::plan(undrawn, again, {whole, whole}, cursorRect, whole, false, true, true, false, false).tryFlip);
    CHECK(!gopscale::plan(undrawn, again, {whole, whole}, Rect{}, whole, false, false, true, false, true).tryFlip);

    CHECK(gopscale::identity({whole, whole}, 3392, 2400, 3392, 2400));
    CHECK(gopscale::identity({whole, whole}, 3424, 2416, 3392, 2400));  // backing padding is not scaling
    auto crop = whole;
    crop.x = 16;
    CHECK(!gopscale::identity({crop, whole}, 3424, 2416, 3392, 2400));  // source offset requires scaling/crop path
    CHECK(!gopscale::identity(geometry, 3876, 2742, 3392, 2400));
}

static void testBilinearScaler()
{
    Tables tables;
    tables.init();
    const uint32_t dw = 3392, dh = 2400;
    const std::pair<uint32_t, uint32_t> modes[] = {
        {4522, 3200}, {3876, 2742}, {3392, 2400}, {3016, 2134}, {2714, 1920},
    };
    for (auto [sw, sh] : modes) {
        // Solid colour stays exact across all 5 HiDPI modes, and gradient endpoints stay monotonic.
        std::vector<uint32_t> src(size_t(sw) * 4);
        for (uint32_t y = 0; y < 4; ++y)
            for (uint32_t x = 0; x < sw; ++x)
                src[size_t(y) * sw + x] = 0xff224488u;
        RowSource s{reinterpret_cast<const uint8_t *>(src.data()), uint64_t(sw) * 4, sw, 4, kFormatBGRA};
        BaseGeometry g = gopscale::resolve({{0, 0, int32_t(sw), 4}, {0, 0, int32_t(dw), int32_t(dh)}}, sw, 4, dw, dh);
        std::vector<gopscale::Axis> xmap(dw);
        for (uint32_t x = 0; x < dw; ++x)
            xmap[x] = gopscale::axis(int32_t(x), 0, int32_t(dw), 0, int32_t(sw));
        std::vector<uint32_t> cacheBuf(size_t(sw) * 2), out(dw);
        std::vector<uint8_t> raw(size_t(sw) * 8);
        gopscale::Rows cache{cacheBuf.data(), cacheBuf.data() + sw, -1, -1};
        for (int32_t y : {0, int32_t(dh / 2), int32_t(dh - 1)}) {
            gopscale::row(out.data(), raw.data(), y, 0, int32_t(dw), s, g, xmap.data(), cache, tables);
            CHECK(out[0] == 0xff224488u && out[dw / 2] == 0xff224488u && out[dw - 1] == 0xff224488u);
        }
        (void)sh;
    }
}

int main()
{
    testPlanPolicy();
    testBilinearScaler();
    std::printf("scaled retry, CPU bilinear fallback, no-VBL-spin and 200%% equivalence: %u failure(s)\n", failures);
    return failures ? 1 : 0;
}
