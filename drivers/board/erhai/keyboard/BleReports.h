// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "BleContacts.h"
#include "KeyState.h"

namespace erhaible {
// KA030 22d9:3869, VersionNumber 768. Report map read from IOHIDUserDevice.
// Its first two collections: keyboard (report 1) and consumer bits (report 2).
constexpr uint8_t keys[] = {
    0x05,0x01,0x09,0x06,0xa1,0x01,0x85,0x01,0x05,0x07,0x19,0xe0,0x29,0xe7,0x15,0x00,
    0x25,0x01,0x75,0x01,0x95,0x08,0x81,0x02,0x95,0x01,0x75,0x08,0x81,0x01,0x95,0x05,
    0x75,0x01,0x05,0x08,0x19,0x01,0x29,0x05,0x91,0x02,0x95,0x01,0x75,0x03,0x91,0x01,
    0x95,0x06,0x75,0x08,0x15,0x00,0x26,0xa4,0x00,0x05,0x07,0x19,0x00,0x2a,0xa4,0x00,
    0x81,0x00,0xc0,0x05,0x0c,0x09,0x01,0xa1,0x01,0x85,0x02,0x15,0x00,0x25,0x01,0x95,
    0x09,0x75,0x01,0x09,0x6f,0x09,0x70,0x09,0xb6,0x09,0xcd,0x09,0xb5,0x09,0xe2,0x09,
    0xe9,0x09,0xea,0x0a,0x24,0x02,0x81,0x02,0x95,0x07,0x75,0x01,0x81,0x01,0xc0,
};
// Report 2's bits in the order of the map's consumer usages.
constexpr uint16_t consumerBits[] = {0x6f,0x70,0xb6,0xcd,0xb5,0xe2,0xe9,0xea,0x224};
// Feed reports 1 and 2 to the attached path's [keyboard.layout] translation.
// Report 1 after its ID is the pogo link's boot report (magnifier = 0x72);
// the pogo consumer packet carries at most two usages as LE16.
inline bool applyKeys(erhaiwire::KeyState &state, const uint8_t *report) {
    if (report[0] == 1) {
        state.keyboard(report+1);
        return true;
    }
    if (report[0] != 2) return false;
    const unsigned bits = report[1] | unsigned(report[2]&1)<<8;
    uint8_t usages[4] = {};
    unsigned n = 0;
    for (unsigned i=0; i<sizeof(consumerBits)/sizeof(consumerBits[0]) && n<2; ++i) {
        if (!(bits>>i & 1)) continue;
        usages[2*n] = uint8_t(consumerBits[i]);
        usages[2*n+1] = uint8_t(consumerBits[i]>>8);
        ++n;
    }
    state.consumer(usages);
    return true;
}
// Whether a report has a key down.
inline bool typed(const uint8_t *report) {
    const unsigned n = report[0] == 1 ? 9 : report[0] == 2 ? 3 : 0;
    for (unsigned i = 1; i < n; ++i) if (report[i]) return true;
    return false;
}
// Lengths include the Report ID. Keyboard is an eight-byte boot report,
// consumer control has nine bits in two bytes, touch is five records plus trailer.
constexpr unsigned reportSize(unsigned id) {
    return id == 1 ? 9 : id == 2 ? 3 : id == 3 ? Decoder::reportSize : 0;
}
struct Report {
    uint8_t bytes[Decoder::reportSize];
    uint64_t sequence = 0;
};

// Caller serializes all operations. Never block or call into another HID
// device under the BLE callback's IOHID workloop gate.
struct Inbox {
    // A memory bound, not a time window: an overrun drops the backlog and
    // sends releases first, so no key or contact stays held.
    static constexpr unsigned capacity = 2048 / sizeof(Report);
    Report pending[capacity];
    unsigned head, count;
    bool enabled, release;

    void clear() {
        while (count) {
            pending[head] = {};
            head = (head+1)%capacity;
            --count;
        }
        release = true;
    }
    void select(bool allow) {
        if (enabled != allow) { clear(); enabled=allow; }
    }
    void push(const Report &r) {
        if (!enabled) return;
        if (count == capacity) clear();
        pending[(head+count)%capacity]=r;
        ++count;
    }
    bool pop(Report &r) {
        if (!count) return false;
        r=pending[head];
        pending[head]={};
        head=(head+1)%capacity;
        --count;
        return true;
    }
};
inline bool nextReport(Inbox *queues, bool keysReady, bool padReady, Report &r) {
    auto &keyQueue=queues[0], &pad=queues[1];
    bool k=keysReady && keyQueue.count, p=padReady && pad.count;
    if (!k && !p) return false;
    // Preserve modifier-down / click / modifier-up ordering when both are ready.
    if (k && (!p || keyQueue.pending[keyQueue.head].sequence < pad.pending[pad.head].sequence))
        return keyQueue.pop(r);
    return pad.pop(r);
}
}
