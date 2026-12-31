// SPDX-License-Identifier: BSD-2-Clause-Patent
// SUPERVOOC on a board whose charger firmware runs the whole fast charge: the handshake, the pumps, the charge curve
// and the protections. This is the session behind ChargePump.h for it: it gives the firmware the cell temperature,
// turns the fast charge on and off, allows it once the handshake is done and maps the firmware's events to the pump
// status. The order of the writes and the events are oplus_adsp_voocphy.c's and oplus_chg_vooc.c's (OnePlusOSS
// android_kernel_modules_and_devicetree_oneplus_sm8750@d50b305f7da9). The charge level and the curve are left to the
// firmware, which reads the gauge and the battery type itself.
#pragma once
#include <stdint.h>
#include "ChargeBoard.h"
#include "ChargeLevers.h"
#include "ChargePump.h"

namespace erhaipower {
struct AdspPump {
    // USB property 15: the event, the adapter's type (bits 14:8) and for event 4 the reason (bits 23:16).
    enum Event : uint8_t {
        None, Present, Ongoing, Absent, Full, BadContact, CellTemp, ConnectorTemp, DummyStart, Copycat, CommError,
        TempRange, CommTimeout, ClockError, SendError, HwVoltage, HwTemp, Crash
    };
    struct Input {
        bool qualified = false;
        int temp = 0, soc = 0, mv = 0;    // 0.1 C, %, one cell
        uint32_t ageMs = 0;               // of the older of temperature and voltage
    };
    static constexpr uint64_t tempMs = 2000;      // the temperature is written this often
    // The firmware protects the cell by it. Lost answers cost seconds each, and the cell warms by less than 1 C in this
    // time.
    static constexpr uint64_t staleMs = 10000;
    static constexpr uint64_t answerMs = 8000;    // a SUPERVOOC adapter has answered by then
    static constexpr uint64_t silentMs = 25000;   // the vendor's watchdog; the firmware reports every 6 s
    static constexpr uint64_t retryMs = 500;      // after a refused write

    PumpStatus status;
    uint32_t lastEvent = 0;               // telemetry: property 15 as last read
    unsigned restarts = 0;

    // The charger service or the channel to it was rebuilt: the firmware lost the session, or this side its answers.
    void reset() { if (phase != Off) stop(PumpStatus::Failed); }
    // Notification 0x52: the buck must stop, the firmware is about to charge directly.
    void buckOff() { if (phase == Starting || phase == Allowed) status.needsBuckOff = true; }

    // Property 15, read after a notification 0x48. Before the enable was answered it is about an earlier session.
    void event(uint32_t raw, uint64_t now) {
        lastEvent = raw;
        if (phase != Starting && phase != Allowed) return;
        const uint8_t what = uint8_t(raw), type = raw >> 8 & 0x7f, reason = uint8_t(raw >> 16);
        heardAt = now;
        switch (what) {
        case Present: case DummyStart: case Ongoing:
            if (type && !svooc(type)) { stop(PumpStatus::Declined); return; }
            status.responded = true;
            if (what == Ongoing) status.delivering = status.needsBuckOff = true;
            // A handshake resets the firmware's temperature and permission. Notifications merge: the first event may
            // be the charge itself.
            if (what != Ongoing || phase == Starting) { phase = Allowed; temp = allow = Due; }
            return;
        case Full:
            if (reason != ConnectorTemp && reason != HwTemp) { stop(PumpStatus::Tail); return; }
            [[fallthrough]];
        case BadContact: case ConnectorTemp: case HwVoltage: case HwTemp:
            status.faulted = true;
            stop(PumpStatus::Failed);
            return;
        case TempRange:
            // The firmware ended the charge to go on with another curve. The buck stays off meanwhile.
            ++restarts;
            status.delivering = false;
            phase = Restarting;
            enable = allow = Due;
            return;
        case Copycat:
            stop(PumpStatus::Declined);
            return;
        case Absent:
            if (phase == Starting) return;        // the source's own reset before the handshake
            [[fallthrough]];
        case CellTemp: case CommError: case CommTimeout: case ClockError: case SendError: case Crash:
            stop(PumpStatus::Failed);
            return;
        }
    }

    const PumpStatus &step(const Input &in, const PumpWant &want, const AdspPumpData &board, int overvoltageMv, uint64_t now) {
        input = in;
        if (want.attachment != attachment) {
            attachment = want.attachment;
            status.faulted = status.responded = false;
            if (phase == Off) status.end = PumpStatus::Idle;
        }
        const bool open = want.session && want.kind == PumpWant::Svooc;
        const bool cell = in.ageMs < staleMs && in.mv < overvoltageMv;
        if (phase == Off) {
            if (open && !opened) {
                opened = true;
                restarted = status.responded = false;
                status.end = PumpStatus::Running;
                phase = Opening;
                temp = enable = Due;
            }
        } else if (phase != Closing) {
            if (!open) stop(PumpStatus::Idle);
            else if (!cell) stop(PumpStatus::Failed);
            else if (phase == Starting && now >= startedAt + answerMs)
                stop(restarted ? PumpStatus::Failed : PumpStatus::Declined);
            else if (phase == Allowed && now >= heardAt + silentMs) stop(PumpStatus::Failed);
            else if ((phase == Starting || phase == Allowed) && now >= tempAt + staleMs) stop(PumpStatus::Failed);
        }
        if (!open) opened = false;
        // The window is for the start: from then on the firmware checks the same itself.
        status.ready = cell && in.qualified && (phase != Off || window(in, board));
        status.seen = want.sequence;
        return status;
    }

    // The next write. The caller has one in flight at a time and reports each with answered().
    Write next(uint64_t now) const {
        if (phase == Off || now < retryAt) return {};
        if (phase == Closing || phase == Restarting) {
            if (enable == Due) return {true, SvoocEn, 0};
            return allow == Due ? Write{true, FastAllow, 0} : Write{};
        }
        if (temp == Due || now >= tempAt + tempMs) return {true, MatchTemp, uint32_t(input.temp)};
        if (phase == Opening) return {true, SvoocEn, 1};
        return allow == Due ? Write{true, FastAllow, 1} : Write{};
    }
    // The session may have moved on while the write was out: a step counts only for the phase that wants it.
    void answered(const Write &w, bool ok, uint64_t now) {
        const bool ending = phase == Closing || phase == Restarting;
        if (!ok) {
            retryAt = now + retryMs;
            if (phase == Opening) stop(PumpStatus::Failed);
            return;
        }
        if (w.lever == MatchTemp) { temp = Done; tempAt = now; }
        if (w.lever == FastAllow && w.value == !ending) allow = Done;
        if (w.lever == SvoocEn && w.value == !ending) enable = Done;
        if (phase == Opening && w.lever == SvoocEn) { phase = Starting; startedAt = heardAt = now; }
        if (!ending || enable == Due || allow == Due) return;
        if (phase == Restarting) {
            phase = Opening;
            restarted = true;
            temp = enable = Due;
            return;
        }
        phase = Off;
        status.needsBuckOff = false;
        status.end = result;
    }

private:
    enum Phase : uint8_t { Off, Opening, Starting, Allowed, Restarting, Closing } phase = Off;
    enum Step : uint8_t { Done, Due } temp = Done, enable = Done, allow = Done;
    PumpStatus::End result = PumpStatus::Idle;
    Input input;
    bool opened = false;                  // this want had its session
    bool restarted = false;
    uint32_t attachment = 0;
    uint64_t tempAt = 0, startedAt = 0, heardAt = 0, retryAt = 0;

    static bool window(const Input &in, const AdspPumpData &b) {
        return in.temp >= b.tempMin && in.temp <= b.tempMax && in.soc <= b.maxSoc &&
            (in.temp <= b.warmTemp || (in.soc <= b.warmSoc && in.mv <= b.warmMv));
    }
    // The types of oplus_chg_vooc.c adapter_id_table that do VOOC (5 V) alone.
    static bool svooc(uint8_t type) {
        return !(type == 0x01 || type == 0x13 || (type >= 0x15 && type <= 0x19) || type == 0x29 || type == 0x34 ||
                 (type >= 0x41 && type <= 0x46));
    }
    // The result stands once both writes were answered: until then the firmware may still charge.
    void stop(PumpStatus::End end) {
        result = end;
        status.delivering = false;
        phase = Closing;
        enable = allow = Due;
    }
};
}
