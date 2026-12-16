// SPDX-License-Identifier: BSD-2-Clause-Patent
// The software I2C master against a simulated bus: open-drain lines that read high a set time after the last side
// lets go (both are let go at time 0, as when the driver takes the pins), and a device at 0x6F that acknowledges
// every byte of a write. Writes, back to back from the first, must succeed however slowly the lines rise. Build:
// c++ -std=c++17 -fsanitize=address,undefined -I.. timed-i2c.cpp
#include "Sm8750TimedI2c.h"
#include <cstdio>
#include <vector>

using namespace sm8750i2c;

namespace {

struct Sim {
    uint64_t t = 0, rise = 0;
    bool masterSda = true, masterScl = true, deviceSda = true;
    uint64_t sdaSince = 0, sclSince = 0;   // when the line was last let go by everyone
    bool seenSda = true, seenScl = true;
    int bit = -1;                            // -1 no transfer; 0-7 data bits; 8 the acknowledge
    bool addressed = false, first = true;
    uint8_t byte = 0;
    std::vector<uint8_t> got;

    bool sda() const { return masterSda && deviceSda && t >= sdaSince + rise; }
    bool scl() const { return masterScl && t >= sclSince + rise; }
    void setSda(bool master, bool device)
    {
        const bool before = masterSda && deviceSda;
        masterSda = master;
        deviceSda = device;
        if (!before && masterSda && deviceSda) sdaSince = t;
    }
    void tick()
    {
        ++t;
        const bool c = scl(), d = sda();
        if (seenScl && c && seenSda && !d) {             // START
            bit = 0, byte = 0, first = true, addressed = false;
        } else if (seenScl && c && !seenSda && d) {      // STOP
            bit = -1;
        } else if (!seenScl && c && bit >= 0 && bit < 8) {
            byte = uint8_t(byte << 1 | d);
            ++bit;
        } else if (seenScl && !c && bit == 8 && deviceSda) {   // after the eighth bit: acknowledge an address match
            if (first) addressed = byte == 0x6f << 1;
            else if (addressed) got.push_back(byte);
            if (addressed) setSda(masterSda, false);
            else bit = -1;
        } else if (seenScl && !c && bit == 8 && !deviceSda) {  // after the acknowledge
            setSda(masterSda, true);
            bit = 0, byte = 0, first = false;
        }
        seenScl = c, seenSda = d;
    }
};

int failures = 0;

void expect(bool ok, const char *what, uint64_t rise)
{
    if (!ok) {
        std::printf("FAIL rise %llu: %s\n", (unsigned long long)rise, what);
        ++failures;
    }
}

void run(uint64_t rise)
{
    Sim sim;
    sim.rise = rise;
    const I2cLines lines = {&sim,
        [](void *c, bool release) { auto *s = static_cast<Sim *>(c); s->setSda(release, s->deviceSda); },
        [](void *c, bool release) {
            auto *s = static_cast<Sim *>(c);
            if (!s->masterScl && release) s->sclSince = s->t;
            s->masterScl = release;
        },
        [](void *c) { return static_cast<Sim *>(c)->sda(); },
        [](void *c) { return static_cast<Sim *>(c)->scl(); },
        [](void *c) {
            auto *s = static_cast<Sim *>(c);
            s->tick();
            return s->t;
        }};
    // The driver's fast-mode timing at 24 MHz (each minimum in whole ticks plus two); a held line ends after 1 ms.
    const I2cTiming fast = {62, 33, 16, 4, 16, 16, 16, 33, 24000};
    TimedI2c bus;
    bus.configure(lines, fast);
    for (uint8_t i = 0; i < 3; ++i) {
        const uint8_t bytes[2] = {uint8_t(0x10 + i), uint8_t(0x80 | i)};
        expect(bus.write(0x6f, bytes, 2) == 0, "back-to-back write", rise);
    }
    const uint8_t none[1] = {0};
    expect(bus.write(0x10, none, 1) == kI2cNxio, "absent device: no acknowledge", rise);
    const uint8_t last[2] = {0x2b, 0x01};
    expect(bus.write(0x6f, last, 2) == 0, "write after a refused address", rise);
    const std::vector<uint8_t> want = {0x10, 0x80, 0x11, 0x81, 0x12, 0x82, 0x2b, 0x01};
    expect(sim.got == want, "the device received every byte", rise);
}

}  // namespace

int main()
{
    for (uint64_t rise : {0, 12, 48, 96}) run(rise);   // 0, 0.5, 2 and 4 us
    std::printf("%s\n", failures ? "FAILED" : "i2c: all passed");
    return failures != 0;
}
