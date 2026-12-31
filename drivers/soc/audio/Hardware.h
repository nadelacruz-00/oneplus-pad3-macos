// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <IOKit/IOLib.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <kern/clock.h>

namespace erhai {
struct Mmio {
    IOMemoryMap *map;
    uintptr_t base;
    bool open(uint64_t physical, unsigned size) {
        IODeviceMemory *memory = IODeviceMemory::withRange(physical, size);
        map = memory ? memory->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
        if (memory) memory->release();
        base = map ? map->getVirtualAddress() : 0;
        return base != 0;
    }
    void close() { if (map) map->release(); map = nullptr; base = 0; }
    uint32_t read(unsigned offset) const {
        uint32_t value;
        asm volatile("ldr %w0, [%1]" : "=r"(value) : "r"(base + offset) : "memory");
        return value;
    }
    void write(unsigned offset, uint32_t value) const {
        asm volatile("str %w0, [%1]\n dsb sy" :: "r"(value), "r"(base + offset) : "memory");
    }
};
inline uint64_t nowNs() {
    uint64_t ns;
    absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
    return ns;
}
inline uint64_t nowMs() {
    return nowNs() / 1000000;
}
constexpr unsigned pcmDirectionBytes = 64 * 1024, pcmIova = 0x40000000;
constexpr unsigned pcmBytes = 3 * pcmDirectionBytes;   // the speaker, the microphones, the external display
// They share one device-lifetime physical allocation and SMMU domain.
bool preparePcmWindow();
bool preparePlaybackHardware();
void releasePlaybackHardware();
void *pcmAt(unsigned offset);
void dmaClean(void *address, unsigned bytes);
void dmaInvalidate(void *address, unsigned bytes);
bool ampsProbe();
int ampsOn(void *);
int ampsOff(void *);
int32_t ampVoltageOffset(unsigned channel);   // as the DSP's protection takes it, once probed
bool linkPins(bool enable);
}
