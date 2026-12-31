// SPDX-License-Identifier: BSD-2-Clause-Patent
// A capture stop the codec bus refuses in part: the rest is shut down all the same, and the next start brings the path up in full.
// The registers are plain memory. They are read and written by arm64 instructions, so the test is built for arm64.
#include <cstdint>
#include <cstdio>
#include <cstdlib>

constexpr int kIOMapAnywhere = 0, kIOMapInhibitCache = 0;
struct IOMemoryMap {
    uintptr_t base;
    uintptr_t getVirtualAddress() { return base; }
    void release() {}
};
struct IODeviceMemory {
    unsigned bytes;
    static IODeviceMemory *withRange(uint64_t, unsigned size) { return new IODeviceMemory{size}; }
    IOMemoryMap *map(int) { return new IOMemoryMap{uintptr_t(calloc(1, bytes))}; }
    void release() {}
};
struct IOService {
    void setProperty(const char *, uint64_t, unsigned) {}
    void setProperty(const char *, const char *) {}
};
static uint64_t mach_absolute_time() { return 0; }
static void absolutetime_to_nanoseconds(uint64_t time, uint64_t *ns) { *ns = time; }
static void IODelay(unsigned) {}
static void IOSleep(unsigned) {}

#include "../CaptureHardware.cpp"

#define CHECK(x) do { if (!(x)) { printf("FAIL %d: %s\n", __LINE__, #x); exit(1); } } while (0)

static bool portRefused, analogRefused, streaming, analog;
static unsigned attached;

extern "C" int erhai_adsp_vrm_enable(const char *, uint32_t) { return 0; }

namespace erhai {
bool SoundWire::start(unsigned) { ++attached; version = 2u << 24; return true; }
bool SoundWire::read(unsigned, uint8_t &value) { value = 0xff; return true; }
bool SoundWire::stream(bool enable) { if (!enable && portRefused) return false; streaming = enable; return true; }
bool prepareWcd(SoundWire &) { return true; }
bool setWcdCapture(SoundWire &, bool enable) { if (!enable && analogRefused) return false; analog = enable; return true; }
}

int main()
{
    using namespace erhai;
    IOService service;
    for (int refused = 0; refused < 4; ++refused) {
        portRefused = analogRefused = false;
        attached = 0;
        CHECK(!captureHardwareOn(&service) && attached == 2 && streaming && analog);
        CHECK(txMacro.read(0) && !(txMacro.read(0x400 + 0x80 * micboard::paths[0].dec) & 16));
        portRefused = refused & 1;
        analogRefused = refused & 2;
        CHECK(!captureHardwareOff(&service) == !refused);
        CHECK(streaming == portRefused && analog == analogRefused);
        for (const auto &gate : gates) CHECK((gate.region->read(gate.offset) & gate.mask) == gate.before);
        CHECK(!captureHardwareOff(&service));
    }
    puts("capture hardware: passed");
}
