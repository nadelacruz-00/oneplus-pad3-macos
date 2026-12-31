// SPDX-License-Identifier: BSD-2-Clause-Patent
// What the capture path has to know of an image sensor, and the one order in which any of them is powered, identified, streamed
// and switched off.
#pragma once
#include <stddef.h>
#include <stdint.h>
namespace erhaicamera {

struct Register { uint16_t address; uint8_t value; };

// A sensor's registers: 16-bit addresses, values of one to three bytes with the highest first.
struct RegisterBus {
    void *context;
    bool (*writer)(void *context, unsigned address, unsigned bytes, unsigned value);
    void (*waiter)(void *context, unsigned us);
    bool write(unsigned address, unsigned bytes, unsigned value) const { return writer(context, address, bytes, value); }
    void delay(unsigned us) const { waiter(context, us); }
    template<size_t N> bool table(const Register (&entries)[N]) const {
        for (const auto &r : entries) if (!write(r.address, 1, r.value)) return false;
        return true;
    }
};

enum class Supply : uint8_t { dovdd, dvdd, avdd };   // I/O, digital core, analogue
constexpr unsigned kSupplies = 3;
constexpr unsigned kGainOne = 1024;                  // gains are in 1/1024
constexpr unsigned kFirstExposure = 1000;            // lines, until the exposure loop has seen a frame

struct SensorChip {
    const char *name;
    unsigned idRegister, id;              // two bytes
    unsigned mclkHz;
    struct { Supply supply; unsigned us; } powerOn[kSupplies];   // each supply and the wait after it; off in the reverse order
    unsigned width, height;               // RAW10 of the one mode used, 30 frames a second
    unsigned lines;                       // of a frame, blanking included
    unsigned linkHz;                      // D-PHY, four lanes
    unsigned bayer;                       // Sm8750CameraABI.h
    struct { unsigned minimum, margin, step; } exposure;   // lines: the shortest, what a frame needs beyond the longest, multiples of
    unsigned gainMax;
    bool (*configure)(const RegisterBus &);
    bool (*controls)(const RegisterBus &, unsigned exposure, unsigned gain);
};

// Ops: supply(Supply, on), reset(released), clock(on), read(address, bytes, value), write(address, bytes, value), delay(us).
// A supply that failed to come up is still taken back: the vote may have reached the PMIC.
template<class Ops> class SensorDevice {
    Ops &io;
    const SensorChip &chip;
    unsigned supplies = 0;
    bool clock = false, resetOwned = false, powered = false, streaming = false, configured = false;
    RegisterBus bus() {
        return {&io, [](void *c, unsigned address, unsigned bytes, unsigned value) { return static_cast<Ops *>(c)->write(address, bytes, value); },
                [](void *c, unsigned us) { static_cast<Ops *>(c)->delay(us); }};
    }
public:
    SensorDevice(Ops &ops, const SensorChip &c): io(ops), chip(c) {}
    // The delays here are the usleep_range() upper bounds of the Linux sc1300cs.c and sc820cs.c power sequences.
    // Supplies and clock, reset held; identify() once the bus is up.
    bool powerOn() {
        if (powered || supplies || clock || resetOwned) return false;
        resetOwned = true;
        if (!io.reset(false)) { powerOff(); return false; }
        for (const auto &s : chip.powerOn) {
            ++supplies;
            if (!io.supply(s.supply, true)) { powerOff(); return false; }
            io.delay(s.us);
        }
        clock = true;
        if (!io.clock(true)) { powerOff(); return false; }
        io.delay(1500);
        return true;
    }
    bool identify() {
        if (!clock || powered) return false;
        if (!io.reset(true)) { powerOff(); return false; }
        io.delay(12000);
        uint32_t id = 0;
        if (!io.read(chip.idRegister, 2, id) || id != chip.id) { powerOff(); return false; }
        powered = true;
        return true;
    }
    bool controls(unsigned exposure, unsigned gain) {
        const auto &e = chip.exposure;
        return powered && exposure >= e.minimum && exposure <= chip.lines - e.margin && exposure % e.step == 0 &&
               gain >= kGainOne && gain <= chip.gainMax && chip.controls(bus(), exposure, gain);
    }
    bool configure() {
        if (!powered || streaming) return false;
        return configured = chip.configure(bus()) && controls(kFirstExposure, kGainOne);
    }
    bool start() {
        if (!powered || !configured || streaming) return false;
        streaming = true;
        return io.write(0x0100, 1, 1);
    }
    bool stop() {
        if (!streaming) return true;
        if (!io.write(0x0100, 1, 0)) return false;
        streaming = false;
        return true;
    }
    void resetAsserted() { streaming = configured = false; }
    bool powerOff() {
        bool ok = true;
        if (streaming) { ok = io.write(0x0100, 1, 0); streaming = false; }
        if (clock) { ok = io.clock(false) && ok; clock = false; io.delay(5500); }
        if (resetOwned) { ok = io.reset(false) && ok; resetOwned = false; io.delay(1500); }
        while (supplies) { ok = io.supply(chip.powerOn[--supplies].supply, false) && ok; io.delay(1500); }
        powered = configured = false;
        return ok;
    }
};
}
