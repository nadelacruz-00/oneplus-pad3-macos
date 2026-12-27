// SPDX-License-Identifier: BSD-2-Clause-Patent
// Event-driven UCSI observation wake slot and change tracker shared between ErhaiPower and Sm8750UsbHost, and the USB-C presence
// word ErhaiPower publishes for Sm8750Dwc3.
#pragma once
#include <stdint.h>
#ifdef KERNEL
#include <IOKit/IOService.h>
#include <libkern/c++/OSData.h>
#include <kern/sched_prim.h>
#endif

namespace erhaipower {

// The port as UCSI last confirmed it, in one word ErhaiPower's worker alone writes (UsbcPort, on IOResources as kResource): bits 1:0
// the state, bits 31:2 the detaches, each a port read empty after a partner or after not knowing. Known: a committed connector status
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
};

struct UsbcPort {
    volatile uint32_t word;               // UsbcPresence
    volatile uint32_t *volatile waiter;   // Sm8750Dwc3's wake-up word: moved and woken after each change of `word`

#ifdef KERNEL
    // Published once ErhaiPower's worker runs, for the rest of the boot; null until then, and without ErhaiPower.
    static UsbcPort *find()
    {
        static UsbcPort *published;
        if (!published)
            if (OSData *d = OSDynamicCast(OSData, IOService::getResourceService()->getProperty(UsbcPresence::kResource)))
                if (d->getLength() == sizeof(UsbcPort))
                    published = static_cast<UsbcPort *>(const_cast<void *>(d->getBytesNoCopy()));
        return published;
    }
    uint32_t read() const { return __atomic_load_n(&word, __ATOMIC_ACQUIRE); }
    // The reader that sleeps: with its word registered before it reads, no change goes unseen.
    void follow(volatile uint32_t *wake) { __atomic_store_n(&waiter, wake, __ATOMIC_SEQ_CST); }
    void publish(uint32_t next)
    {
        if (next == word) return;
        __atomic_store_n(&word, next, __ATOMIC_SEQ_CST);
        if (volatile uint32_t *wake = __atomic_load_n(&waiter, __ATOMIC_SEQ_CST)) {
            __atomic_add_fetch(wake, 1, __ATOMIC_RELEASE);
            thread_wakeup((event_t)(uintptr_t)wake);
        }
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
