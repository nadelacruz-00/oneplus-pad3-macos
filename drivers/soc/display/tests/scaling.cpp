// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "DpuScale.h"
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <utility>

using namespace sm8750dpu::scale;

struct Hw {
    std::map<unsigned long long, unsigned> r;
    unsigned writes = 0;
    unsigned rd(unsigned long long p) { return r[p]; }
    void wr(unsigned long long p, unsigned v)
    {
        r[p] = v;
        ++writes;
    }
};

// Invert the vendor preload and phase formulas to reconstruct the modeled Q21 sample span.
static std::pair<int64_t, int64_t> sampleSpanFromRegs(Hw &h, unsigned long long b, uint32_t dstCount,
                                                      uint32_t halfSupport, bool vertical)
{
    const uint32_t xy = h.rd(b + 0x008);
    const uint32_t ext = h.rd(b + (vertical ? 0x104 : 0x100));
    const uint32_t preloadReg = h.rd(b + 0xa20);
    const uint32_t step = h.rd(b + (vertical ? 0xa14 : 0xa10));
    const uint32_t phase = h.rd(b + (vertical ? 0xa94 : 0xa90));
    const int64_t roiStart = vertical ? int64_t(xy >> 16) : int64_t(xy & 0xffff);
    const int64_t leftFtch = int64_t((ext >> 8) & 0xff);
    const int64_t preload = vertical ? int64_t((preloadReg >> 8) & 0x7f) : int64_t(preloadReg & 0x7f);
    const int64_t sampleBase = roiStart - leftFtch + preload - int64_t(halfSupport + 2);
    const int64_t first = (sampleBase << 21) + int64_t(phase);
    const int64_t last = first + int64_t(dstCount - 1) * int64_t(step);
    return {first, last};
}

constexpr Box kWhole{0, 0, 3392, 2400};

// A frame in a part of the panel: together the pipes draw that part and nothing else, each from where the one before it stopped.
static void testBox(const Box &to, uint32_t sw, uint32_t sh)
{
    Hw h;
    uint32_t edge = to.x;
    int64_t next = 0;
    for (unsigned p = 0; p < 4; ++p) {
        const unsigned long long b = 0x1000ull + p * 0x2000ull;
        for (auto r : kRegs)
            h.r[b + r] = 0;
        h.r[b + 0xa00] = kQseed4Version;
        h.r[b + 0x000] = h.r[b + 0x00c] = 2400u << 16 | 848u;
        h.r[b + 0x008] = p * 848u;
        h.r[b + 0x010] = p % 2 * 848u;   // two pipes on a pair of mixers
        const auto boot = h.r;
        Saved s;
        assert(capture(h, b, s, 3392, 2400) && supported(s, sw, sh, to));
        h.writes = 0;
        const bool draws = program(h, b, s, sw, sh, to, 0, 0, false) != kSepLuts;
        assert(draws == (to.x < (p + 1) * 848 && to.x + to.w > p * 848));
        if (!draws) {
            assert(!h.writes);
            continue;
        }
        const uint32_t size = h.rd(b + 0x00c), at = h.rd(b + 0x010), width = size & 0xffff;
        assert(h.rd(b + 0xa48) == size && size >> 16 == to.h && at >> 16 == to.y);
        assert(p / 2 * 1696 + (at & 0xffff) == edge && (at & 0xffff) + width <= (p % 2 + 1) * 848);
        const auto span = sampleSpanFromRegs(h, b, width, kHalfSupportH, false);
        assert(edge == to.x || span.first == next);
        const int64_t step = h.rd(b + 0xa10);
        assert(edge != to.x || std::llabs(span.first - (step - int64_t(kUnitStep)) / 2) <= kInitPhaseRound + 1);   // pixel centres
        next = span.second + step;
        edge += width;
        restore(h, b, s);
        for (auto r : kRegs)
            assert(r == 0xa04 || h.r.at(b + r) == boot.at(b + r));
    }
    assert(edge == to.x + to.w);
}

int main()
{
    for (const Box &to : {kWhole, Box{0, 246, 3392, 1908}, Box{96, 0, 3200, 2400}, Box{1021, 0, 1350, 2400}, Box{848, 0, 1696, 2400}, Box{736, 660, 1920, 1080}})
        for (const auto &size : {std::pair<uint32_t, uint32_t>{1920, 1080}, {1280, 720}, {4096, 2304}})
            testBox(to, size.first, size.second);

    struct ModeExpect {
        uint32_t sw, sh;
        uint32_t stepX, stepY;
        uint32_t phaseX0, phaseY;
        uint8_t left[4], right[4];
        uint32_t req[4], preloadX[4];
        uint32_t preloadY;
        unsigned lut;
    };
    // QSEED3_V1_10_LITE (SM8750 0x3004) reference values for all four scaled HiDPI modes on 4x848 pipes.
    const ModeExpect modes[] = {
        {4522, 3200, 2795790, 2796202, 0x059487, 0x059555, {0, 5, 5, 5}, {6, 5, 6, 0}, {1136, 1141, 1141, 1136}, {7, 12, 12, 12}, 3, 2},
        {3876, 2742, 2396391, 2395996, 0x028873, 0x0287ae, {0, 5, 5, 5}, {5, 5, 5, 0}, {974, 979, 979, 974}, {7, 12, 12, 12}, 3, 1},
        {3016, 2134, 1864684, 1864717, 0x1e79f6, 0x1e7a06, {0, 6, 6, 6}, {6, 6, 6, 0}, {760, 766, 766, 760}, {6, 12, 12, 12}, 2, 0},
        {2714, 1920, 1677968, 1677721, 0x1d0d48, 0x1d0ccc, {0, 5, 6, 5}, {6, 6, 6, 0}, {684, 690, 690, 684}, {6, 12, 12, 12}, 2, 0},
    };

    const uint32_t cropOrigins[][2] = {{0, 0}, {16, 8}};
    for (const auto &origin : cropOrigins) {
        const uint32_t sx = origin[0], sy = origin[1];
        for (const auto &m : modes) {
            Hw h;
            Saved s[4];
            for (unsigned p = 0; p < 4; ++p) {
                const unsigned long long b = 0x1000ull + p * 0x2000ull;
                h.r[b + 0xa00] = kQseed4Version;
                h.r[b + 0x000] = (2400u << 16) | 848u;
                h.r[b + 0x008] = p * 848u;
                h.r[b + 0x00c] = h.r[b + 0x000];
                for (auto r : kRegs)
                    if (!h.r.count(b + r))
                        h.r[b + r] = 0;
            }
            const auto original = h.r;
            const bool tenBit = sx != 0;
            for (unsigned p = 0; p < 4; ++p) {
                const unsigned long long b = 0x1000ull + p * 0x2000ull;
                assert(capture(h, b, s[p], 3392, 2400));
                assert(supported(s[p], m.sw, m.sh, kWhole));
                assert(program(h, b, s[p], m.sw, m.sh, kWhole, sx, sy, tenBit) == m.lut);
            }

            std::pair<int64_t, int64_t> spanX[4];
            for (unsigned p = 0; p < 4; ++p) {
                const unsigned long long b = 0x1000ull + p * 0x2000ull;
                const uint32_t xy = h.rd(b + 0x008), sz = h.rd(b + 0x000);
                const uint32_t roiX = xy & 0xffff, roiY = xy >> 16;
                const uint32_t roiW = sz & 0xffff, roiH = sz >> 16;
                const uint32_t lr = h.rd(b + 0x100), tb = h.rd(b + 0x104);
                const uint32_t req = h.rd(b + 0x108);
                const uint32_t leftF = (lr >> 8) & 0xff, rightF = (lr >> 24) & 0xff;
                const uint32_t topF = (tb >> 8) & 0xff, btmF = (tb >> 24) & 0xff;

                // All three color-plane SW_PIX_EXT blocks agree, repeat fields are 0, REQ_PIXELS == QSEED3_SRC_SIZE.
                for (unsigned c = 0; c < 3; ++c) {
                    const unsigned long long ext = b + 0x100 + c * 0x10;
                    assert(h.rd(ext) == lr && h.rd(ext + 4) == tb && h.rd(ext + 8) == req);
                }
                assert((lr & 0x00ff00ffu) == 0 && (tb & 0x00ff00ffu) == 0);
                assert(leftF == m.left[p] && rightF == m.right[p] && topF == 0 && btmF == 0);
                assert((req & 0xffff) == m.req[p] && (req >> 16) == m.sh);
                assert((req & 0xffff) == roiW + leftF + rightF && (req >> 16) == roiH + topF + btmF);
                assert(h.rd(b + 0xa40) == req && h.rd(b + 0xa44) == req);
                assert(h.rd(b + 0xa48) == ((2400u << 16) | 848u));
                assert(h.rd(b + 0x00c) == original.at(b + 0x00c));
                assert(h.rd(b + 0xa10) == m.stepX && h.rd(b + 0xa18) == m.stepX);
                assert(h.rd(b + 0xa14) == m.stepY && h.rd(b + 0xa1c) == m.stepY);
                assert(h.rd(b + 0xa90) == h.rd(b + 0xa98) && h.rd(b + 0xa90) < kUnitStep);
                if (p == 0)
                    assert(h.rd(b + 0xa90) == m.phaseX0);
                assert(h.rd(b + 0xa94) == m.phaseY && h.rd(b + 0xa9c) == m.phaseY);
                const uint32_t wantPreload = (m.preloadY << 24) | (m.preloadX[p] << 16) | (m.preloadY << 8) | m.preloadX[p];
                assert(h.rd(b + 0xa20) == wantPreload);
                assert(h.rd(b + 0xa04) == (tenBit ? 0x80020001u : 0x80024001u) && h.rd(b + 0xa4c) == kLutSwap);
                for (unsigned i = 0; i < kSepLutWords; ++i)
                    assert(h.rd(b + 0xb00 + 4 * i) == kSepLut[m.lut][i]);

                // Both ends of the fetched DMA interval on both axes stay strictly inside [sx, sx+sw) x [sy, sy+sh).
                const int64_t fetchX0 = int64_t(roiX) - int64_t(leftF);
                const int64_t fetchX1 = int64_t(roiX) + int64_t(roiW) + int64_t(rightF);
                const int64_t fetchY0 = int64_t(roiY) - int64_t(topF);
                const int64_t fetchY1 = int64_t(roiY) + int64_t(roiH) + int64_t(btmF);
                assert(fetchX0 >= int64_t(sx) && fetchX1 <= int64_t(sx + m.sw));
                assert(fetchY0 >= int64_t(sy) && fetchY1 <= int64_t(sy + m.sh));

                spanX[p] = sampleSpanFromRegs(h, b, 848, kHalfSupportH, false);
                const auto spanY = sampleSpanFromRegs(h, b, 2400, kHalfSupportV, true);
                const int64_t wantBaseY = floorShift(int64_t(m.stepY) - int64_t(kUnitStep), 1) + kInitPhaseRound;
                assert(spanY.first == (int64_t(sy) << 21) + wantBaseY);
                // The programmed window covers the separable LUT's four coefficients around the modeled seam sample.
                const int64_t firstPx = floorShift(spanX[p].first, 21);
                const int64_t lastPx = floorShift(spanX[p].second, 21);
                if (p > 0)
                    assert(firstPx - 1 >= fetchX0);
                if (p < 3)
                    assert(lastPx + 2 < fetchX1);
            }

            // The reconstructed grid starts at the global phase and is continuous across all three seams.
            const int64_t wantBaseX = floorShift(int64_t(m.stepX) - int64_t(kUnitStep), 1) + kInitPhaseRound;
            assert(spanX[0].first == (int64_t(sx) << 21) + wantBaseX);
            for (unsigned p = 0; p < 3; ++p)
                assert(spanX[p].second + int64_t(m.stepX) == spanX[p + 1].first);

            // Perturbing pipe 1's preload breaks the modeled seam continuity.
            const unsigned long long p1 = 0x1000ull + 0x2000ull;
            const uint32_t savedPreload = h.rd(p1 + 0xa20);
            h.r[p1 + 0xa20] = (savedPreload & ~0x7fu) | ((savedPreload & 0x7fu) - 1);
            assert(spanX[0].second + int64_t(m.stepX) != sampleSpanFromRegs(h, p1, 848, kHalfSupportH, false).first);
            h.r[p1 + 0xa20] = savedPreload;

            // Restoration brings back every saved register in kRegs and leaves nothing outside LUT/ctrl altered.
            for (unsigned p = 0; p < 4; ++p) {
                const unsigned long long b = 0x1000ull + p * 0x2000ull;
                restore(h, b, s[p]);
                assert((h.rd(b + 0xa04) & 1u) == 0);
            }
            for (const auto &[reg, value] : h.r) {
                const unsigned long long off = (reg - 0x1000ull) % 0x2000ull;
                const bool lut = (off >= 0xb00 && off < 0xb00 + 4 * kSepLutWords) || off == kLutCtrl;
                assert(original.count(reg) ? value == original.at(reg) : lut);
            }
        }
    }

    // Same-size crop (3392x2400 at non-zero origin): 1:1 step, exact unit-step phase, continuous seams, DMA inside crop.
    {
        Hw h;
        Saved s[4];
        std::pair<int64_t, int64_t> spanX[4];
        for (unsigned p = 0; p < 4; ++p) {
            const unsigned long long b = 0x1000ull + p * 0x2000ull;
            h.r[b + 0xa00] = kQseed4Version;
            h.r[b + 0x000] = (2400u << 16) | 848u;
            h.r[b + 0x008] = p * 848u;
            h.r[b + 0x00c] = h.r[b + 0x000];
            for (auto r : kRegs)
                if (!h.r.count(b + r))
                    h.r[b + r] = 0;
            assert(capture(h, b, s[p], 3392, 2400));
            assert(supported(s[p], 3392, 2400, kWhole));
            assert(program(h, b, s[p], 3392, 2400, kWhole, 32, 16, false) == 0);
            assert(h.rd(b + 0xa10) == kUnitStep && h.rd(b + 0xa14) == kUnitStep);
            assert(h.rd(b + 0xa90) == uint32_t(kInitPhaseRound) && h.rd(b + 0xa94) == uint32_t(kInitPhaseRound));
            const uint32_t xy = h.rd(b + 0x008), sz = h.rd(b + 0x000), lr = h.rd(b + 0x100), tb = h.rd(b + 0x104);
            assert(int64_t(xy & 0xffff) - int64_t((lr >> 8) & 0xff) >= 32);
            assert(int64_t(xy & 0xffff) + int64_t(sz & 0xffff) + int64_t((lr >> 24) & 0xff) <= 32 + 3392);
            assert(int64_t(xy >> 16) - int64_t((tb >> 8) & 0xff) >= 16);
            assert(int64_t(xy >> 16) + int64_t(sz >> 16) + int64_t((tb >> 24) & 0xff) <= 16 + 2400);
            spanX[p] = sampleSpanFromRegs(h, b, 848, kHalfSupportH, false);
        }
        assert(spanX[0].first == (int64_t(32) << 21) + kInitPhaseRound);
        for (unsigned p = 0; p < 3; ++p)
            assert(spanX[p].second + int64_t(kUnitStep) == spanX[p + 1].first);
    }

    // Stock filter LUT invariants: sum to 256, linear second table, step thresholds match libqseed3.
    const unsigned edges[][2] = {{kUnitStep, 0}, {kUnitStep + 1, 1}, {kUnitStep * 5 / 4, 2}, {kUnitStep * 2 - 1, 4},
                                 {kUnitStep * 2, 5}, {kUnitStep * 4 - 1, 8}, {kUnitStep * 4, 9}, {kMaxPhaseStep, 9}};
    for (auto e : edges)
        assert(lutRow(e[0], kUnitStep) == e[1] && lutRow(kUnitStep, e[0]) == e[1]);
    for (unsigned t = 0; t < kSepLuts; ++t)
        for (unsigned i = 0; i < kSepLutWords; ++i) {
            const uint32_t w = kSepLut[t][i];
            assert(((w >> 24) + ((w >> 16) & 0xff) + ((w >> 8) & 0xff) + (w & 0xff)) % 256 == 0);
            if (t == 1)
                assert(w == (((256u - 4 * i) & 0xff) << 16 | (4 * i) << 8));
        }

    // Preflight and program agree on invalid inputs (zero source, zero-width pipe slice, step > 24-bit) with zero writes.
    {
        Hw h;
        const unsigned long long b = 0x1000;
        h.r[b + 0xa00] = kQseed4Version;
        h.r[b + 0x000] = (2400u << 16) | 848u;
        h.r[b + 0x008] = 0;
        h.r[b + 0x00c] = h.r[b + 0x000];
        for (auto r : kRegs)
            if (!h.r.count(b + r))
                h.r[b + r] = 0;
        Saved s;
        assert(capture(h, b, s, 3392, 2400));
        h.writes = 0;
        for (auto bad : {std::pair<uint32_t, uint32_t>{0, 2400}, {3, 2400}, {8193, 2400}, {4522, 0}}) {
            assert(!supported(s, bad.first, bad.second, kWhole));
            assert(program(h, b, s, bad.first, bad.second, kWhole, 0, 0, false) == kSepLuts);
        }
        assert(h.writes == 0);

        Axis badAxis;
        assert(!axis(8, 1, 0, 1, kHalfSupportH, badAxis));  // 0x1000000 is the first unencodable phase step.
        assert(!axis(4522, 3392, 3000, 848, kHalfSupportH, badAxis));
        h.r[b + 0xa00] = 0x1002;
        assert(!capture(h, b, s, 3392, 2400));
    }

    std::puts("QSEED3_V1_10_LITE split-pipe overfetch, preload, phase continuity, crop bounds and guards passed");
}
