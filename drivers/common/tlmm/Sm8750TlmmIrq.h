// SPDX-License-Identifier: BSD-2-Clause-Patent
// SM8750 TLMM summary-SPI (SPI 208) GPIO interrupt helper building on PianoIrq.h:
// adds optional INTR_CFG wakeup_enable (bit 7 -> PDC, gated on hardware bit 6
// wakeup_present per Linux drivers/pinctrl/qcom/pinctrl-msm.c and pinctrl-sm8750.c)
// and board-aware reserved-pin checks while keeping the PianoTlmmIrq Shared ABI.
#pragma once
#include <PianoIrq.h>
#include <string.h>
#ifdef KERNEL
#include <IOKit/IODeviceTreeSupport.h>
#endif

namespace sm8750tlmm {
namespace {

using pianoirq::tlmm::Trigger;

// Linux drivers/pinctrl/qcom/pinctrl-msm.c (msm_gpio_irq_reqres) and
// pinctrl-sm8750.c: INTR_CFG bit 7 (kCfgWakeupEnable) forwards edges to PDC
// only when bit 6 (kCfgWakeupPresent) is set on the pin; keep bit 7 clear when
// disabled/masked so a masked pin never wakes PDC.
constexpr uint32_t intrCfg(uint32_t found, Trigger t, bool enable, bool wakeupEnable = false)
{
    const uint32_t base = pianoirq::tlmm::intrCfg(found, t, enable);
    const bool wake = enable && wakeupEnable && (found & pianoirq::tlmm::kCfgWakeupPresent);
    return wake ? (base | pianoirq::tlmm::kCfgWakeupEnable) : base;
}

struct GpioRange {
    uint16_t start, count;
};

// Board / DT gpio-reserved-ranges (<start, count> pairs, never accessed by HLOS).
// On OnePlus Pad 2 Pro (arch/arm64/boot/dts/qcom/sm8750-erhai.dts pinctrl@f100000):
// gpio-reserved-ranges = <36 4>, <74 1>; GPIO48..51 are HLOS Touch SPI4, not TZ.
struct ReservedRanges {
    static constexpr unsigned kMaxRanges = 8;
    GpioRange ranges[kMaxRanges];
    unsigned count;

    constexpr bool contains(unsigned gpio) const
    {
        for (unsigned i = 0; i < count && i < kMaxRanges; ++i) {
            const unsigned s = ranges[i].start, n = ranges[i].count;
            if (gpio >= s && gpio < s + n) return true;
        }
        return false;
    }

    static constexpr ReservedRanges erhaiDefault()
    {
        return {{{36, 4}, {74, 1}, {}, {}, {}, {}, {}, {}}, 2};
    }

    static constexpr ReservedRanges pianoDefault()
    {
        return {{{36, 4}, {48, 4}, {74, 1}, {}, {}, {}, {}, {}}, 3};
    }

    static uint32_t readBe32(const uint8_t *p)
    {
        return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
    }

    static uint32_t readLe32(const uint8_t *p)
    {
        return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
    }

    static bool decodeCells(const uint8_t *bytes, size_t len, bool bigEndian, ReservedRanges &out)
    {
        if (!bytes || len < 8 || (len % 8) != 0) return false;
        const unsigned pairs = unsigned(len / 8);
        if (pairs > kMaxRanges) return false;
        ReservedRanges parsed = {{}, 0};
        for (unsigned i = 0; i < pairs; ++i) {
            const uint8_t *cell = bytes + size_t(i) * 8;
            const uint32_t start = bigEndian ? readBe32(cell) : readLe32(cell);
            const uint32_t span = bigEndian ? readBe32(cell + 4) : readLe32(cell + 4);
            if (!span || start >= pianoirq::tlmm::kGpios || span > pianoirq::tlmm::kGpios - start) return false;
            parsed.ranges[parsed.count++] = {uint16_t(start), uint16_t(span)};
        }
        out = parsed;
        return true;
    }

    // Accepts FDT big-endian <start count> u32 cells or ADT little-endian u32 cells.
    static bool parseDtProperty(const uint8_t *bytes, size_t len, ReservedRanges &out)
    {
        return decodeCells(bytes, len, true, out) || decodeCells(bytes, len, false, out);
    }

    static bool compatibleHas(const char *compat, size_t len, const char *needle)
    {
        if (!compat || !len || !needle || !needle[0]) return false;
        const size_t nlen = strlen(needle);
        size_t pos = 0;
        while (pos < len) {
            size_t end = pos;
            while (end < len && compat[end] != '\0') ++end;
            if (end - pos == nlen && memcmp(compat + pos, needle, nlen) == 0) return true;
            pos = end + 1;
        }
        return false;
    }

    static ReservedRanges resolve(const uint8_t *dtRanges, size_t dtRangesLen,
                                  const char *compat = nullptr, size_t compatLen = 0)
    {
        ReservedRanges parsed = {{}, 0};
        if (parseDtProperty(dtRanges, dtRangesLen, parsed)) return parsed;
        if (compatibleHas(compat, compatLen, "oneplus,erhai")) return erhaiDefault();
        if (compatibleHas(compat, compatLen, "xiaomi,piano")) return pianoDefault();
        return erhaiDefault();
    }
};

#ifdef KERNEL
inline ReservedRanges loadDtReservedRanges()
{
    const char *const paths[] = {"/arm-io/tlmm", "/arm-io/pinctrl", "/chosen"};
    for (const char *path : paths) {
        IORegistryEntry *entry = IORegistryEntry::fromPath(path, gIODTPlane);
        if (!entry) continue;
        ReservedRanges parsed = {{}, 0};
        bool ok = false;
        if (OSData *d = OSDynamicCast(OSData, entry->getProperty("gpio-reserved-ranges")))
            ok = ReservedRanges::parseDtProperty(static_cast<const uint8_t *>(d->getBytesNoCopy()),
                                                 d->getLength(), parsed);
        entry->release();
        if (ok) return parsed;
    }
    ReservedRanges fallback = ReservedRanges::erhaiDefault();
    if (IORegistryEntry *root = IORegistryEntry::fromPath("/", gIODTPlane)) {
        if (OSData *c = OSDynamicCast(OSData, root->getProperty("compatible")))
            fallback = ReservedRanges::resolve(nullptr, 0, static_cast<const char *>(c->getBytesNoCopy()),
                                               c->getLength());
        root->release();
    }
    return fallback;
}

inline const ReservedRanges &activeReservedRanges()
{
    static ReservedRanges cached;
    static volatile uint32_t state = 0;   // 0 uninit, 1 loading, 2 ready
    if (__atomic_load_n(&state, __ATOMIC_ACQUIRE) == 2u) return cached;
    uint32_t expected = 0;
    if (__atomic_compare_exchange_n(&state, &expected, 1u, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        cached = loadDtReservedRanges();
        __atomic_store_n(&state, 2u, __ATOMIC_RELEASE);
        return cached;
    }
    while (__atomic_load_n(&state, __ATOMIC_ACQUIRE) != 2u) {}
    return cached;
}
#endif

inline bool isReservedGpio(unsigned gpio)
{
#ifdef KERNEL
    return activeReservedRanges().contains(gpio);
#else
    return ReservedRanges::erhaiDefault().contains(gpio);
#endif
}

#ifdef KERNEL
inline pianoirq::tlmm::Shared *shared(const char *who, char *why, size_t whySize)
{
    using namespace pianoirq;
    using namespace pianoirq::tlmm;
    IOService *resources = IOService::getResourceService();
    if (!resources) {
        snprintf(why, whySize, "no IOResources");
        return nullptr;
    }
    for (unsigned attempt = 0;; ++attempt) {
        if (OSData *d = OSDynamicCast(OSData, resources->getProperty(kResource))) {
            Shared *s = d->getLength() == sizeof(Shared)
                            ? static_cast<Shared *>(const_cast<void *>(d->getBytesNoCopy()))
                            : nullptr;
            if (!s || s->magic != kMagic || s->version != kVersion) {
                snprintf(why, whySize, "%s has another layout", kResource);
                return nullptr;
            }
            return s;
        }
        if (attempt) {
            if (attempt > 300) {
                snprintf(why, whySize, "INTID %u is taken but %s never appeared", intid(kSpiTlmmSummary), kResource);
                return nullptr;
            }
            // PianoIrq.h shared(): wait up to 300 * 10 ms for a concurrent SPI 208 owner to publish PianoTlmmIrq.
            IOSleep(10);
            continue;
        }
        Shared zero = {};
        OSData *d = OSData::withBytes(&zero, sizeof zero);
        if (!d) {
            snprintf(why, whySize, "no memory");
            return nullptr;
        }
        Shared *s = static_cast<Shared *>(const_cast<void *>(d->getBytesNoCopy()));
        s->magic = kMagic;
        s->version = kVersion;
        s->intid = intid(kSpiTlmmSummary);
        strlcpy(s->owner, who, sizeof s->owner);
        Owner &o = owner();
        if (!o.va) o.va = mapDevice(kBase, kBytes);
        if (!o.va) {
            d->release();
            snprintf(why, whySize, "the TLMM block does not map");
            return nullptr;
        }
        for (unsigned g = 0; g < kGpios && !s->foreign; ++g)
            if (!isReservedGpio(g) && foreignEnabled(rd32(o.va + g * kStride + kIntrCfg))) s->foreign = g + 1;
        if (resources->getProperty(kResource)) {
            d->release();
            continue;
        }
        if (s->foreign) {
            s->state = kStateRefused;
        } else {
            const IOReturn r = o.line.attach(s->intid, false, summaryHandler, s);
            if (r == kIOReturnExclusiveAccess) {
                d->release();
                continue;
            }
            s->state = r == kIOReturnSuccess ? kStateUp : kStateRefused;
            if (r != kIOReturnSuccess) snprintf(why, whySize, "armcpu_spi_attach(%u): %#x", s->intid, r);
        }
        IOService::publishResource(kResource, d);
        d->release();
        return s;
    }
}

struct Pin {
    pianoirq::tlmm::Shared *s;
    unsigned slot, gpio;
    uintptr_t page;
    uint32_t armed, masked;
    bool ok;

    bool live() const { return ok && s->state == pianoirq::tlmm::kStateUp; }
    uint32_t gen() const { return ok ? pianoirq::generation(&s->gen[slot]) : 0; }
    bool latched() const { return pianoirq::rd32(page + pianoirq::tlmm::kIntrStatus) & 1; }
    void clear()
    {
        pianoirq::wr32(page + pianoirq::tlmm::kIntrStatus, 0);
        pianoirq::dsb();
    }
    void arm()
    {
        pianoirq::wr32(page + pianoirq::tlmm::kIntrCfg, armed);
        pianoirq::dsb();
    }
    void mask()
    {
        pianoirq::wr32(page + pianoirq::tlmm::kIntrCfg, masked);
        pianoirq::dsb();
    }
    bool wait(uint32_t seen, uint32_t ms) { return ok && pianoirq::waitFor(&s->gen[slot], seen, ms); }
    void latchOnly(uintptr_t pageVa, Trigger t, bool wakeupEnable = false)
    {
        page = pageVa;
        const uint32_t found = pianoirq::rd32(pageVa + pianoirq::tlmm::kIntrCfg);
        masked = intrCfg(found, t, false, wakeupEnable);
        armed = intrCfg(found, t, true, wakeupEnable);
        mask();
        clear();
    }
    bool open(const char *who, unsigned gpioValue, uintptr_t pageVa, Trigger t, char *why, size_t whySize,
              bool wakeupEnable = false)
    {
        using namespace pianoirq::tlmm;
        ok = false;
        gpio = gpioValue;
        if (whySize) why[0] = 0;
        if (gpio >= kGpios || isReservedGpio(gpio)) {
            snprintf(why, whySize, "gpio%u is not the HLOS's", gpio);
            return false;
        }
        latchOnly(pageVa, t, wakeupEnable);
        s = shared(who, why, whySize);
        if (!s) return false;
        if (s->state != kStateUp) {
            if (s->foreign)
                snprintf(why, whySize, "gpio%u is enabled to the apps processor by someone else: the summary line stays off",
                         s->foreign - 1);
            else if (!why[0])
                snprintf(why, whySize, "the summary line is %s",
                         s->state == kStateStorm ? "disabled (storm)" : "not attached");
            return false;
        }
        for (unsigned i = 0; i < kSlots; ++i) {
            const uint32_t bit = 1u << i, before = __atomic_fetch_or(&s->claimed, bit, __ATOMIC_ACQ_REL);
            if (before & bit) continue;
            slot = i;
            s->masked[i] = masked;
            __atomic_store_n(&s->gpio1[i], gpio + 1, __ATOMIC_RELEASE);
            ok = true;
            return true;
        }
        snprintf(why, whySize, "no free slot (%u in use)", kSlots);
        return false;
    }
};
#endif  // KERNEL

}  // namespace
}  // namespace sm8750tlmm
