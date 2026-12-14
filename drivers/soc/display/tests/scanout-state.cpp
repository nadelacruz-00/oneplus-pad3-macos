// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "DpuFlip.h"
#include <cstdio>
#include <map>
#include <vector>

using namespace sm8750dpu;

namespace sm8750dpu {
namespace smmu {
bool managedPage(uint64_t) { return true; }
uint64_t dramEnd() { return 0xc00000000ull; }
} // namespace smmu
} // namespace sm8750dpu

struct Hw {
    std::map<uint64_t, uint32_t> registers;
    std::vector<uint64_t> writes;
    uint32_t rd(uint64_t address) { return registers[address]; }
    void wr(uint64_t address, uint32_t value)
    {
        registers[address] = value;
        writes.push_back(address);
    }
    void barrier() {}
    unsigned scaleWrites() const
    {
        unsigned count = 0;
        for (auto address : writes)
            for (unsigned i = 0; i < 4; ++i)
                for (auto offset : scale::kRegs)
                    count += address == kMdp + kPipes[i].base + offset;
        return count;
    }
};

static unsigned failures;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++failures; } } while (0)

int main()
{
    Sm8750DpuFlipRequest request{};
    request.size = sizeof request;
    request.version = kSm8750DpuFlipVersion;
    request.format = flip::kFourccBgra;
    request.width = uint64_t(1) << 62;  // width * 4 must not wrap and validate a short row
    request.height = request.sourceWidth = request.sourceHeight = 1;
    request.rowBytes = 64;
    CHECK(flip::checkSurface(request).result == kSm8750DpuFlipStride);
    CHECK(!sm8750DpuFlipResultFits(16));
    CHECK(!sm8750DpuFlipResultFits(offsetof(Sm8750DpuFlipRequest, result)));
    CHECK(sm8750DpuFlipResultFits(offsetof(Sm8750DpuFlipRequest, result) + sizeof(uint32_t)));

    Hw hw;
    flip::Flipper<Hw> flipper(hw);
    flipper.path.count = 4;
    flipper.path.ctl = 0;
    flipper.scaleReady = true;
    for (unsigned i = 0; i < 4; ++i) {
        auto &pipe = flipper.path.pipe[i];
        pipe.pipe = i;
        const uint64_t base = kMdp + kPipes[i].base;
        hw.registers[base + 0xa00] = scale::kQseed4Version;
        hw.registers[base + kSrcSize] = hw.registers[base + kOutSize] = (kPanelHeight << 16) | (kPanelWidth / 4);
        hw.registers[base + kSrcXy] = i * (kPanelWidth / 4);
        CHECK(scale::capture(hw, base, flipper.scaling[i], kPanelWidth, kPanelHeight));
    }
    flipper.programmed = flip::Target{};
    flipper.programmedValid = true;

    // Default 200% native geometry: zero QSEED register writes (identical to main).
    flip::Target native{0x10000000, 13568, true, 0, 0, kPanelWidth, kPanelHeight};
    flipper.program(native);
    CHECK(hw.scaleWrites() == 0);
    hw.writes.clear();

    // Switch to 175% (3876x2742): programs QSEED once across all 4 pipes.
    flip::Target frame{0x10000000, 15552, true, 0, 0, 3876, 2742};
    flipper.program(frame);
    CHECK(hw.scaleWrites() == 4 * scale::kCount);
    hw.writes.clear();

    // Next backing buffer with identical geometry: zero QSEED writes.
    frame.base += smmu::kSlotBytes;
    flipper.program(frame);
    CHECK(hw.scaleWrites() == 0);
    hw.writes.clear();

    // Switch to 250% (2714x1920): programs QSEED again.
    frame.sourceWidth = 2714;
    frame.sourceHeight = 1920;
    flipper.program(frame);
    CHECK(hw.scaleWrites() == 4 * scale::kCount);
    hw.writes.clear();

    frame.base -= smmu::kSlotBytes;
    flipper.program(frame);
    CHECK(hw.scaleWrites() == 0);
    hw.writes.clear();

    // Mode/power discontinuity invalidates cached programming.
    flipper.invalidateCleanEpochs();
    flipper.program(frame);
    CHECK(hw.scaleWrites() == 4 * scale::kCount);
    hw.writes.clear();

    // Rollback follows staged registers even when current never latched.
    CHECK(!flipper.current.surface);
    flipper.program(flip::Target{});
    CHECK(hw.scaleWrites() == 4 * scale::kCount);
    for (unsigned i = 0; i < 4; ++i)
        for (unsigned j = 0; j < scale::kCount; ++j)
            CHECK(hw.rd(kMdp + kPipes[i].base + scale::kRegs[j]) == flipper.scaling[i].value[j]);

    std::printf("scanout range, default-200%% zero-QSEED-writes, register cache and rollback: %u failure(s)\n", failures);
    return failures ? 1 : 0;
}
