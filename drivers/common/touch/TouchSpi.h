// SPDX-License-Identifier: BSD-2-Clause-Patent
// TouchSpiTiming.h's bus on four TLMM pins, driven from the calling thread. The driver sets the pins up and puts them back.
#pragma once
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>
#include <Sm8750Irq.h>
#include "TouchSpiTlmm.h"

static inline void touch_delay_us(unsigned us) { IODelay(us); }

namespace sm8750touch {

// One pin's register page: CTL, IO, INTR_CFG and INTR_STATUS in words 0 to 3.
struct Pin {
    IOMemoryMap *map;
    volatile uint32_t *regs;
    uint32_t control, output, intr;   // as found
    bool open(unsigned n, bool readOnly = false) {
        constexpr uint32_t base = sm8750irq::tlmm::kBase, stride = sm8750irq::tlmm::kStride;
        auto *mem = IODeviceMemory::withRange(base + n * stride, stride);
        map = mem ? mem->map(kIOMapAnywhere | kIOMapInhibitCache | (readOnly ? kIOMapReadOnly : 0)) : nullptr;
        OSSafeReleaseNULL(mem);
        if (!map) return false;
        regs = reinterpret_cast<volatile uint32_t *>(map->getVirtualAddress());
        control = regs[0]; output = regs[1] & 2; intr = regs[2];
        return true;
    }
    void configure(unsigned drive, bool out) { regs[0] = touch_tlmm_gpio(control, drive, out); }
    void restore() { regs[1] = output; regs[0] = control; }
    bool high() const { return regs[1] & 1u; }
    void set(bool high) {
        regs[1] = high ? 2 : 0;
        __builtin_arm_dsb(0xf);
    }
};

struct SpiBus : touch_spi {
    Pin pin[4];   // in touch_spi_pin's order

    static constexpr unsigned drive(unsigned n) { return n % 2 ? 1 : 2; }   // MOSI and CS 4 mA, MISO and CLK 6 mA
    bool open(unsigned n, unsigned gpio) {
        if (!pin[n].open(gpio)) return false;
        regs[n] = pin[n].regs;
        return true;
    }
    void setRate(unsigned maxHz) {
        uint64_t cntfrq = 0;
        __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(cntfrq));
        half_cycle_ticks = touch_spi_half_cycle_ticks(cntfrq, maxHz);
    }
};

}  // namespace sm8750touch
