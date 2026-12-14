// SPDX-License-Identifier: BSD-2-Clause-Patent
// Event-driven UCSI observation wake slot and change tracker shared between ErhaiPower and Sm8750UsbHost, and the USB-C presence
// word ErhaiPower publishes for Sm8750Dwc3.
#pragma once
#include <stdint.h>
#ifdef KERNEL
#include <IOKit/IOService.h>
#include <libkern/c++/OSData.h>
#endif

namespace erhaipower {

// The port as UCSI last confirmed it, in one word ErhaiPower's worker alone writes (on IOResources as kResource): bits 1:0 the
// state, bits 31:2 the detaches, each a port read empty after a partner or after not knowing. Known: a committed connector status
// stands (no failure, link change or change indication since). Sm8750Dwc3 ends its session at a detach, as Linux's dwc3-qcom does
// when the role leaves device; a refresh or a repeated status changes nothing.
struct UsbcPresence {
    static constexpr const char *kResource = "ErhaiUsbcPresence";
    static constexpr uint32_t kUnknown = 0, kEmpty = 1, kPartner = 2;

    static uint32_t next(uint32_t word, bool known, bool connected)
    {
        const uint32_t state = !known ? kUnknown : connected ? kPartner : kEmpty;
        return ((word & ~3u) + (state == kEmpty && (word & 3u) != kEmpty ? 4u : 0u)) | state;
    }
    static uint32_t detaches(uint32_t word) { return word >> 2; }
    static bool empty(uint32_t word) { return (word & 3u) == kEmpty; }
#ifdef KERNEL
    // A reader's copy of the word: found on IOResources once ErhaiPower's worker has published it (it stays for the boot), read
    // with acquire against the worker's release store. False and 0 until then, and without ErhaiPower.
    static bool read(uint32_t *word)
    {
        static const volatile uint32_t *published;
        if (!published)
            if (OSData *d = OSDynamicCast(OSData, IOService::getResourceService()->getProperty(kResource)))
                if (d->getLength() == sizeof(uint32_t)) published = static_cast<const volatile uint32_t *>(d->getBytesNoCopy());
        *word = published ? __atomic_load_n(published, __ATOMIC_ACQUIRE) : 0;
        return published != nullptr;
    }
#endif
};

struct UsbcWakeKey {
    bool ready = false;
    bool valid = false;
    uint32_t pd = 0;
    uint32_t generation = 0;
    uint16_t ucsiVersion = 0;
    uint8_t connector = 0;
    uint8_t statusBytes = 0;
    uint8_t status[16] = {};

    bool operator==(const UsbcWakeKey &o) const
    {
        if (ready != o.ready || valid != o.valid || pd != o.pd || generation != o.generation ||
            ucsiVersion != o.ucsiVersion || connector != o.connector || statusBytes != o.statusBytes)
            return false;
        for (unsigned i = 0; i < 16; ++i)
            if (status[i] != o.status[i]) return false;
        return true;
    }
    bool operator!=(const UsbcWakeKey &o) const { return !(*this == o); }
};

struct UsbcWakeTracker {
    bool initialized = false;
    UsbcWakeKey last{};

    bool observe(const UsbcWakeKey &next)
    {
        if (!initialized || next != last) {
            initialized = true;
            last = next;
            return true;
        }
        return false;
    }
};

struct UsbcWakeSlot {
    uint32_t claimed = 0;
    void (*wake)(void *) = nullptr;
    void *ctx = nullptr;

    bool attach(void (*fn)(void *), void *arg)
    {
        if (!fn) return false;
        uint32_t expected = 0;
        if (!__atomic_compare_exchange_n(&claimed, &expected, 1u, false, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
            return false;
        ctx = arg;
        __atomic_store_n(&wake, fn, __ATOMIC_RELEASE);
        return true;
    }

    void notify()
    {
        void (*fn)(void *) = __atomic_load_n(&wake, __ATOMIC_ACQUIRE);
        if (fn) fn(ctx);
    }
};

}  // namespace erhaipower
