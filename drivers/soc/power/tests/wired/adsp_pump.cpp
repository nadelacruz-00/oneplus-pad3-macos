// SPDX-License-Identifier: BSD-2-Clause-Patent
// The charging model and the session of a charger firmware that runs SUPERVOOC itself (AdspPump.h), together against
// a model of that firmware. One tick is one read cycle of the battery manager, with at most one write in it.
#include "ErhaiPowerBoard.h"
#include "ChargeModel.h"
#include "AdspPump.h"
#include <assert.h>
using namespace erhaipower;

constexpr uint64_t tickMs = 100;
constexpr uint8_t svoocType = 0x3b, voocType = 0x19;

struct Sim {
    ChargeModel m;
    AdspPump pump;
    Facts f;
    uint64_t now = 1000;
    // The firmware: what was written to it, and what it reports.
    bool enabled = false, allowed = false, charging = false, dead = false, mute = false;
    int temp = -1;
    uint8_t type = svoocType;
    uint64_t dueAt = 0;
    uint32_t status = 0, icl = Supply::releaseUA;
    unsigned handshakes = 0;
    uint32_t ageMs = 0;
    bool lose = false;                             // the answer to the next temperature
    uint64_t lostUntil = 0;

    Sim() {
        m.fixedMv = ERHAI_FIXED_PD_MV; m.maxInputUA = ERHAI_PD_INPUT_MAX_UA;
        m.pumpSourceUA = ERHAI_PUMP_SOURCE_5V_UA;
        f.battery.known = f.battery.qualified = true;
        f.battery.mv = 3800; f.battery.ma = 1000; f.battery.temp = 250; f.battery.capacity = 3000; f.battery.cycles = 10;
        f.battery.fccKnown = f.battery.fccMaxKnown = f.battery.enableKnown = true;
        f.battery.fccUA = 6000000; f.battery.fccMaxUA = 6000000; f.battery.enable = 1;
        f.usb.known = true; f.port.known = true;
    }
    void plug() {
        f.usb.online = f.port.connected = f.port.sink = true;
        f.usb.vbusUV = 5000000; f.usb.iclUA = 500000; f.usb.adapterType = 2;
    }
    void unplug() {
        f.usb.online = f.port.connected = false; f.usb.vbusUV = 0;
        if (charging || handshakes) event(AdspPump::Absent);
        charging = false; handshakes = 0; dueAt = 0;
    }
    void event(uint8_t what, uint8_t reason = 0) {
        status = what | uint32_t(type) << 8 | uint32_t(reason) << 16;
        pump.event(status, now);
    }
    void firmware() {
        if (!enabled) { if (charging) { charging = false; f.usb.vbusUV = 5000000; } return; }
        if (dead || !dueAt || now < dueAt) return;
        if (!handshakes) {
            ++handshakes;
            allowed = false; temp = -1;           // its configuration starts over
            event(AdspPump::Present);
            dueAt = now + 500;
        } else if (!charging) {
            dueAt = now + 500;
            if (!allowed) return;
            assert(temp == f.battery.temp);       // the curve is chosen by it
            pump.buckOff();
            charging = true;
            dueAt = now + 2000;
        } else {
            f.usb.vbusUV = 10000000;
            if (!mute) event(AdspPump::Ongoing);
            dueAt = now + 6000;
        }
    }
    void write(const Write &w) {
        if (w.lever == MatchTemp) temp = int(w.value);
        if (w.lever == FastAllow) allowed = w.value;
        if (w.lever == Icl) icl = w.value;
        if (w.lever == Pdo) f.usb.vbusUV = w.value * 1000;
        if (w.lever == ChgEn) f.battery.enable = w.value;
        if (w.lever == SvoocEn) {
            enabled = w.value;
            handshakes = 0;
            dueAt = enabled && f.usb.online && type ? now + 1000 : 0;
        }
    }
    void tick() {
        now += tickMs;
        firmware();
        AdspPump::Input in;
        ageMs = f.battery.known ? 0 : ageMs + tickMs;
        in.ageMs = ageMs; in.qualified = f.battery.qualified;
        in.temp = f.battery.temp; in.soc = int(f.battery.capacity / 100); in.mv = f.battery.mv;
        f.pump = pump.step(in, m.pumpWant, kAdspPump, kCell.overvoltageMv, now);
        if (lostUntil) {
            if (now < lostUntil) return;
            lostUntil = 0;
            answer(m.levers.pending, -60);
            return;
        }
        Write w = m.decide(f, now);
        if (!w.valid) w = m.take(pump.next(now));
        if (!w.valid) return;
        assert(!charging || w.lever != Icl || !w.value || !enabled);   // the buck never comes back under a running charge
        if (!dead) write(w);
        if (lose && w.lever == MatchTemp) { lose = false; lostUntil = now + 2500; return; }
        answer(w, dead ? -60 : 0);
    }
    void answer(const Write &w, int result) {
        if (m.levers.pumped) pump.answered(w, !result, now);
        m.ack(result, now);
    }
    void run(uint64_t ms) { for (const uint64_t end = now + ms; now < end;) tick(); }
    bool fast() const { return charging && enabled && allowed && !icl && m.supply.path == Supply::Pump; }
    // The buck charges again and the firmware's fast charge is off.
    bool normal() const { return !charging && !enabled && !allowed && icl && !m.supply.suspended && m.supply.path != Supply::Pump; }
    static Sim charge() {
        Sim s;
        s.plug(); s.run(10000);
        assert(s.fast() && s.f.pump.responded && s.f.pump.delivering);
        return s;
    }
};

static void full() {
    Sim s = Sim::charge();
    s.run(60000);
    assert(s.fast() && s.pump.restarts == 0);
    s.f.battery.temp = 310; s.run(2500);
    assert(s.temp == 310);
    s.event(AdspPump::Full);
    s.run(3000);
    assert(s.normal() && s.f.pump.end == PumpStatus::Tail && s.m.supply.pump.tail);
}

// Whatever ends a session, the buck input comes back.
static void endings() {
    for (unsigned e = AdspPump::Absent; e <= AdspPump::Crash; ++e) {
        if (e == AdspPump::Full || e == AdspPump::DummyStart || e == AdspPump::TempRange) continue;
        Sim s = Sim::charge();
        s.event(uint8_t(e));
        s.run(3000);
        assert(s.normal());
        const bool fault = e == AdspPump::BadContact || e == AdspPump::ConnectorTemp || e >= AdspPump::HwVoltage;
        s.run(90000);                              // past the first backoff
        assert(s.fast() == (!(fault && e != AdspPump::Crash)));
    }
    Sim hot = Sim::charge();
    hot.event(AdspPump::Full, AdspPump::ConnectorTemp);
    hot.run(90000);
    assert(hot.normal() && hot.m.supply.pump.blocked);
    Sim out = Sim::charge();
    out.unplug(); out.run(8000);
    assert(!out.enabled && !out.allowed && out.icl && !out.m.online);
    out.plug(); out.run(10000);
    assert(out.fast());                            // a new attachment starts at once
}

static void otherChargers() {
    Sim silent;
    silent.type = 0; silent.plug(); silent.run(5000);
    assert(silent.enabled && silent.icl);          // the buck charges meanwhile
    silent.run(8000);
    assert(silent.normal() && !silent.m.supply.pump.evidence);
    Sim vooc;
    vooc.type = voocType; vooc.plug(); vooc.run(5000);
    assert(vooc.normal() && vooc.f.pump.end == PumpStatus::Declined);
    Sim pd;
    pd.plug(); pd.f.port.pd = true; pd.f.port.pdos = 2;
    pd.f.port.pdo[0] = 5000 / 50 << 10 | 300 | 1u << 26; pd.f.port.pdo[1] = 9000 / 50 << 10 | 300;
    pd.f.usb.adapterType = 0;
    pd.run(20000);
    assert(!pd.enabled && pd.m.supply.path == Supply::Fixed9);
}

static void anotherCurve() {
    Sim s = Sim::charge();
    s.f.battery.temp = 360;
    s.event(AdspPump::TempRange);
    s.charging = false; s.f.usb.vbusUV = 5000000;
    s.run(500);
    assert(!s.icl);                                // no buck in between
    s.run(9000);
    assert(s.fast() && s.pump.restarts == 1 && s.temp == 360);
}

static void silence() {
    Sim s = Sim::charge();
    s.mute = true;
    s.run(18000);                                  // the last event was up to 6 s before
    assert(s.fast());
    s.run(10000);
    assert(s.normal());
    // Notifications merged into one: the first event seen is the charge.
    Sim merged;
    merged.plug(); merged.run(1500);
    merged.handshakes = 1; merged.charging = merged.allowed = true; merged.dueAt = merged.now + 6000;
    merged.event(AdspPump::Ongoing);
    merged.run(1000);
    assert(merged.fast());
}

static void window() {
    const struct { int temp; unsigned capacity; int mv; bool runs; } cells[] = {
        {-10, 3000, 3800, false}, {0, 3000, 3800, true}, {500, 5000, 3900, true}, {510, 5000, 3900, false},
        {450, 5600, 3900, false}, {450, 5000, 4010, false}, {440, 9000, 4300, true}, {250, 9600, 4400, false},
    };
    for (const auto &c : cells) {
        Sim s;
        s.f.battery.temp = c.temp; s.f.battery.capacity = c.capacity; s.f.battery.mv = c.mv;
        s.plug(); s.run(10000);
        assert(s.fast() == c.runs);
    }
    // Only the start is gated: the firmware ends a running charge itself, but not past the cell's voltage limit.
    Sim s = Sim::charge();
    s.f.battery.capacity = 9700; s.f.battery.mv = 4400; s.run(5000);
    assert(s.fast());
    s.f.battery.mv = kCell.overvoltageMv; s.run(3000);
    assert(s.normal());
    Sim fake;
    fake.f.battery.qualified = false; fake.plug(); fake.run(10000);
    assert(!fake.enabled);
}

static void limitHeld() {
    Sim s = Sim::charge();
    s.f.limit = 80; s.f.battery.capacity = 8000; s.f.battery.mv = 4200;
    s.run(5000);
    assert(s.normal() && s.m.held && !s.m.pumpWant.bypass);
}

static void lost() {
    // The channel stops answering: nothing is taken as closed before the writes were answered.
    Sim s = Sim::charge();
    s.dead = true; s.run(12000);
    assert(s.f.pump.end == PumpStatus::Running);
    s.dead = false; s.run(3000);
    assert(s.normal());
    // The charger service restarts and starts over.
    Sim r = Sim::charge();
    r.enabled = r.allowed = r.charging = false; r.handshakes = 0; r.dueAt = 0; r.icl = Supply::releaseUA;
    r.f.usb.vbusUV = 5000000;
    r.m.firmwareReset(); r.pump.reset();
    r.run(5000);
    assert(r.normal());
    r.run(90000);
    assert(r.fast());
}

static void readings() {
    Sim s = Sim::charge();
    s.f.battery.known = false; s.run(6000);
    assert(s.fast());
    s.run(7000);
    assert(s.normal());
    Sim w = Sim::charge();
    w.lose = true; w.run(9000);
    assert(!w.lose && w.fast());
}

// The adapter that answered was unplugged while the session could not close: the next source is not that adapter.
static void replaced() {
    Sim s = Sim::charge();
    s.dead = true; s.unplug(); s.run(6000);
    s.dead = false; s.type = 0;
    s.plug(); s.f.usb.adapterType = 0; s.f.port.pd = true; s.f.port.pdos = 1;
    s.f.port.pdo[0] = 5000 / 50 << 10 | 50 | 1u << 26;
    s.run(20000);
    assert(!s.enabled && !s.f.pump.responded && !s.m.supply.pump.evidence && s.icl != ERHAI_PUMP_SOURCE_5V_UA);
}

// A write that was out when the session ended does not count for the end.
static void crossed() {
    AdspPump p;
    AdspPump::Input in;
    in.qualified = true; in.temp = 250; in.soc = 30; in.mv = 3800;
    PumpWant want;
    want.session = true;
    const auto put = [&](Lever l, uint32_t value) {
        const Write w = p.next(0);
        assert(w.valid && w.lever == l && w.value == value);
        return w;
    };
    p.step(in, want, kAdspPump, kCell.overvoltageMv, 0);
    p.answered(put(MatchTemp, 250), true, 0);
    p.answered(put(SvoocEn, 1), true, 0);
    p.event(AdspPump::Present | svoocType << 8, 0);
    p.answered(put(MatchTemp, 250), true, 0);
    const Write allow = put(FastAllow, 1);
    p.event(AdspPump::CommError, 0);
    p.answered(allow, true, 0);
    p.answered(put(SvoocEn, 0), true, 0);
    assert(p.status.end == PumpStatus::Running);
    p.answered(put(FastAllow, 0), true, 0);
    assert(p.status.end == PumpStatus::Failed && !p.next(0).valid);
}

int main() { full(); endings(); otherChargers(); anotherCurve(); silence(); window(); limitHeld(); lost(); readings(); replaced(); crossed(); }
