// SPDX-License-Identifier: BSD-2-Clause-Patent
// Origin: lenzhang/UniXNU-xiaomipad8pro@2438556c77c90c22c7b76e57eb8b40c44b35f1af
//   package/ErhaiBacklight/BitI2c.h (copyright 2026 Leo Zhang, BSD-2-Clause-Patent): the software I2C master on two
//   TLMM pins, open drain (a line is driven low or released to its pull-up, never driven high), register writes and
//   register reads with a repeated START, clock stretching honoured, the nine-clock bus recovery.
// Changed here: the bus timing is kept by the counter instead of whole-microsecond delays. Each phase waits until its
// minimum time (I2C-bus specification UM10204, table 10) has passed since the edge it is measured from; the bus free
// time after a STOP is kept before the next START; a repeated START waits for SDA to read high before SCL rises (SCL
// rising first would make the release of SDA a STOP); a held clock ends on a time limit; results are 0 or a negative
// errno value.
// The caller's line writes have completed when they return (strongly ordered memory and a barrier), so a time read
// after a write is not before its edge and a minimum measured from it to the next write holds on the wire. A released
// line is high only when it reads high: the high phase is measured from when SCL reads high and the bus free time from
// when SDA does, so a slow rise (about 2 us on the pump buses, longer than tBUF) is not taken for a busy bus.
#pragma once
#include <stdint.h>

namespace erhaipump {

struct I2cLines {
    void *ctx;
    void (*sda)(void *ctx, bool release);
    void (*scl)(void *ctx, bool release);
    bool (*readSda)(void *ctx);
    bool (*readScl)(void *ctx);
    uint64_t (*now)(void *ctx);   // counter ticks
};

// Minimum phase times in counter ticks; each includes the tick a reading of the counter can lag its edge by.
struct I2cTiming {
    uint64_t cycle;        // 1 / fSCL max, rising edge to rising edge
    uint64_t low, high;    // tLOW, tHIGH
    uint64_t dataSetup;    // tSU;DAT
    uint64_t startHold;    // tHD;STA
    uint64_t startSetup;   // tSU;STA
    uint64_t stopSetup;    // tSU;STO
    uint64_t busFree;      // tBUF
    uint64_t stretch;      // a clock held low longer than this ends the transfer
};
// The minimums in nanoseconds, in the order of I2cTiming (UM10204 table 10, fast mode and standard mode).
constexpr uint32_t kFastModeNs[8] = {2500, 1300, 600, 100, 600, 600, 600, 1300};
constexpr uint32_t kStandardModeNs[8] = {10000, 4700, 4000, 250, 4000, 4700, 4000, 4700};

enum : int { kI2cNxio = -6, kI2cIo = -5, kI2cBusy = -16, kI2cTimedOut = -60 };

class TimedI2c {
public:
    void configure(const I2cLines &lines, const I2cTiming &timing)
    {
        io_ = lines;
        t_ = timing;
        lastStop_ = lastRise_ = lastFall_ = 0;
    }

    // Frees a bus a device holds (SDA still low once released): up to nine clocks until SDA is released, then a START
    // and a STOP.
    bool recover()
    {
        bool held = !sdaHigh();
        for (unsigned i = 0; i < 9 && held; ++i) {
            io_.scl(io_.ctx, false);
            lastFall_ = io_.now(io_.ctx);
            until(lastFall_ + t_.low);
            if (!sclHigh()) return false;
            until(lastRise_ + t_.high);
            held = !io_.readSda(io_.ctx);
        }
        io_.sda(io_.ctx, false);
        const uint64_t fell = io_.now(io_.ctx);
        until(later(fell + t_.startHold, lastRise_ + t_.stopSetup));
        const bool free = sdaHigh();
        lastStop_ = io_.now(io_.ctx);
        return free && io_.readScl(io_.ctx);
    }
    // START, address+W, bytes, STOP.
    int write(uint8_t address, const uint8_t *bytes, unsigned n) { return run(address, bytes, n, nullptr, 0); }
    // START, address+W, the register bytes, repeated START, address+R, n bytes (ACK all but the last), STOP.
    int writeRead(uint8_t address, const uint8_t *w, unsigned wn, uint8_t *r, unsigned rn)
    {
        return run(address, w, wn, r, rn);
    }

private:
    static uint64_t later(uint64_t a, uint64_t b) { return a > b ? a : b; }
    void until(uint64_t deadline)
    {
        while (io_.now(io_.ctx) < deadline) {}
    }
    int run(uint8_t address, const uint8_t *w, unsigned wn, uint8_t *r, unsigned rn)
    {
        if ((!io_.readSda(io_.ctx) || !io_.readScl(io_.ctx)) && !recover()) return kI2cBusy;
        const int result = transfer(address, w, wn, r, rn);
        stop();
        return result;
    }
    int transfer(uint8_t address, const uint8_t *w, unsigned wn, uint8_t *r, unsigned rn)
    {
        int e = 0;
        if (wn || !rn) {
            if (!start(false)) return kI2cBusy;
            if (!writeByte(uint8_t(address << 1), &e)) return e ? e : kI2cNxio;
            for (unsigned i = 0; i < wn; ++i)
                if (!writeByte(w[i], &e)) return e ? e : kI2cIo;
        }
        if (!rn) return 0;
        if (!start(wn != 0)) return kI2cBusy;   // a repeated START after the register bytes
        if (!writeByte(uint8_t(address << 1 | 1), &e)) return e ? e : kI2cNxio;
        for (unsigned i = 0; i < rn; ++i)
            if (!readByte(&r[i], i + 1 < rn, &e)) return e;
        return 0;
    }
    // Releases SCL and waits until it reads high (a device may hold it low).
    bool sclHigh()
    {
        io_.scl(io_.ctx, true);
        const uint64_t limit = io_.now(io_.ctx) + t_.stretch;
        while (!io_.readScl(io_.ctx))
            if (io_.now(io_.ctx) > limit) return false;
        lastRise_ = io_.now(io_.ctx);
        return true;
    }
    // Releases SDA and waits until it reads high (a device may hold it low).
    bool sdaHigh()
    {
        io_.sda(io_.ctx, true);
        const uint64_t limit = io_.now(io_.ctx) + t_.stretch;
        while (!io_.readSda(io_.ctx))
            if (io_.now(io_.ctx) > limit) return false;
        return true;
    }
    // START (bus idle: both lines high) or repeated START (SCL low after an acknowledge): SDA falls while SCL is high.
    // Leaves SCL low.
    bool start(bool repeated)
    {
        if (repeated) {
            if (!sdaHigh()) return false;
            until(later(lastFall_ + t_.low, lastRise_ + t_.cycle));
            if (!sclHigh()) return false;
            until(lastRise_ + t_.startSetup);
        } else {
            until(lastStop_ + t_.busFree);
        }
        if (!io_.readSda(io_.ctx)) return false;   // someone else holds SDA
        io_.sda(io_.ctx, false);
        until(io_.now(io_.ctx) + t_.startHold);
        io_.scl(io_.ctx, false);
        lastFall_ = io_.now(io_.ctx);
        return true;
    }
    // SCL low on entry (or released and held by a device after a failed bit); both lines released on return.
    void stop()
    {
        io_.sda(io_.ctx, false);
        const uint64_t set = io_.now(io_.ctx);
        until(later(later(lastFall_ + t_.low, set + t_.dataSetup), lastRise_ + t_.cycle));
        sclHigh();
        until(lastRise_ + t_.stopSetup);
        sdaHigh();
        lastStop_ = io_.now(io_.ctx);
    }
    // One bit, SCL low on entry and exit; returns SDA as sampled at the end of the high phase.
    bool bit(bool release, int *e)
    {
        io_.sda(io_.ctx, release);
        const uint64_t set = io_.now(io_.ctx);
        until(later(later(lastFall_ + t_.low, set + t_.dataSetup), lastRise_ + t_.cycle));
        if (!sclHigh()) {
            *e = kI2cTimedOut;
            return false;
        }
        until(lastRise_ + t_.high);
        const bool level = io_.readSda(io_.ctx);
        io_.scl(io_.ctx, false);
        lastFall_ = io_.now(io_.ctx);
        return level;
    }
    bool writeByte(uint8_t byte, int *e)
    {
        for (int i = 7; i >= 0; --i) {
            bit((byte >> i) & 1, e);
            if (*e) return false;
        }
        const bool nack = bit(true, e);   // the device pulls SDA low to acknowledge
        return !*e && !nack;
    }
    bool readByte(uint8_t *byte, bool ack, int *e)
    {
        uint8_t v = 0;
        for (int i = 0; i < 8; ++i) {
            v = uint8_t(v << 1 | (bit(true, e) ? 1 : 0));
            if (*e) return false;
        }
        bit(!ack, e);
        *byte = v;
        return !*e;
    }

    I2cLines io_ = {};
    I2cTiming t_ = {};
    uint64_t lastStop_ = 0, lastRise_ = 0, lastFall_ = 0;
};

}  // namespace erhaipump
