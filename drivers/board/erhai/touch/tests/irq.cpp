// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <Sm8750TlmmIrq.h>
#include "ErhaiBoard.h"
#include "TouchBoard.h"
#include <cassert>

int main() {
    using namespace pianoirq;
    using namespace pianoirq::tlmm;
    static_assert(intid(kSpiTlmmSummary)==240);
    static_assert(!reserved(162));
    const auto masked=pianoirq::tlmm::intrCfg(0xffffffff,Trigger::falling,false);
    const auto armed=pianoirq::tlmm::intrCfg(masked,Trigger::falling,true);
    assert(targetsKpss(armed));
    assert(((armed>>kCfgDetectShift)&3)==2);
    assert((armed&kCfgPolarity) && (armed&kCfgRawStatus));
    assert(!(armed&kCfgWakeupEnable));
    assert((armed ^ masked)==kCfgEnable);
    assert(pianoirq::tlmm::intrCfg(armed,Trigger::falling,false)==masked);

    // Issue #106: OnePlus Pad 2 Pro (erhai) gpio-reserved-ranges are <36 4>, <74 1>;
    // Touch SPI4 pins GPIO48..51 (MISO, MOSI, CLK, CS) and IRQ GPIO162 are HLOS-owned.
    const auto erhaiRanges = sm8750tlmm::ReservedRanges::erhaiDefault();
    assert(erhaiRanges.count == erhaitouchboard::tlmm_reserved_range_count);
    for (unsigned i = 0; i < erhaiRanges.count; ++i) {
        assert(erhaiRanges.ranges[i].start == erhaitouchboard::tlmm_reserved_ranges[i].start);
        assert(erhaiRanges.ranges[i].count == erhaitouchboard::tlmm_reserved_ranges[i].count);
    }
    for (unsigned g = 36; g < 40; ++g) assert(sm8750tlmm::isReservedGpio(g));
    assert(sm8750tlmm::isReservedGpio(74));
    assert(!sm8750tlmm::isReservedGpio(35) && !sm8750tlmm::isReservedGpio(40));
    assert(!sm8750tlmm::isReservedGpio(73) && !sm8750tlmm::isReservedGpio(75));
    for (unsigned g = erhai::miso; g <= erhai::cs; ++g) assert(!sm8750tlmm::isReservedGpio(g));
    assert(!sm8750tlmm::isReservedGpio(erhai::irq));

    // FDT big-endian and ADT little-endian gpio-reserved-ranges parsing + board compatible fallback.
    const uint8_t fdtBe[] = {
        0, 0, 0, 36, 0, 0, 0, 4,
        0, 0, 0, 74, 0, 0, 0, 1,
    };
    sm8750tlmm::ReservedRanges parsed{};
    assert(sm8750tlmm::ReservedRanges::parseDtProperty(fdtBe, sizeof(fdtBe), parsed));
    assert(parsed.contains(36) && parsed.contains(39) && parsed.contains(74));
    assert(!parsed.contains(48) && !parsed.contains(51));

    const uint8_t adtLe[] = {
        12, 0, 0, 0, 2, 0, 0, 0,
    };
    assert(sm8750tlmm::ReservedRanges::parseDtProperty(adtLe, sizeof(adtLe), parsed));
    assert(parsed.contains(12) && parsed.contains(13) && !parsed.contains(14));

    // Out-of-range or zero-count cells fail closed to safe fallback.
    const uint8_t badZero[] = {0, 0, 0, 36, 0, 0, 0, 0};
    const uint8_t badOob[] = {0, 0, 0, 210, 0, 0, 0, 10};
    assert(!sm8750tlmm::ReservedRanges::parseDtProperty(badZero, sizeof(badZero), parsed));
    assert(!sm8750tlmm::ReservedRanges::parseDtProperty(badOob, sizeof(badOob), parsed));

    const char erhaiCompat[] = "K114cAP\0oneplus,erhai\0qcom,sm8750";
    const auto resolvedErhai = sm8750tlmm::ReservedRanges::resolve(nullptr, 0, erhaiCompat, sizeof(erhaiCompat));
    assert(resolvedErhai.contains(36) && resolvedErhai.contains(74) && !resolvedErhai.contains(48));

    const char pianoCompat[] = "xiaomi,piano\0qcom,sm8750";
    const auto resolvedPiano = sm8750tlmm::ReservedRanges::resolve(nullptr, 0, pianoCompat, sizeof(pianoCompat));
    assert(resolvedPiano.contains(36) && resolvedPiano.contains(48) && resolvedPiano.contains(74));

    // GPIO162 wakeupEnable sets INTR_CFG bit 7 (kCfgWakeupEnable -> PDC) only while armed.
    const uint32_t wakeMasked = sm8750tlmm::intrCfg(0xffffffff, Trigger::falling, false, true);
    const uint32_t wakeArmed = sm8750tlmm::intrCfg(0xffffffff, Trigger::falling, true, true);
    assert(!(wakeMasked & kCfgEnable) && !(wakeMasked & kCfgWakeupEnable));
    assert((wakeArmed & kCfgEnable) && (wakeArmed & kCfgWakeupEnable));
    return 0;
}
