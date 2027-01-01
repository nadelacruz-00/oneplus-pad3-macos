// SPDX-License-Identifier: GPL-2.0-only
// drivers/input/keyboard/oneplus-pogo-keyboard.c, linux-sm8750 658c139dd9f3.
#pragma once
#include "PogoProtocol.h"

namespace erhaiwire {
struct Contact {
    uint16_t x, y;
    uint8_t flags;
    bool down() const { return flags & 2; }
    // Linux drivers/input/keyboard/oneplus-pogo-keyboard.c (pogo_kb_report_touchpad):
    // bit 0 is set for a confident finger (MT_TOOL_FINGER) and cleared for a palm (MT_TOOL_PALM).
    bool palm() const { return (flags & 3) == 2; }
};
struct Contacts {
    static constexpr unsigned slotCount = 5;
    Contact slots[slotCount];
    uint8_t buttons;
    uint8_t thumb;   // its slot + 1, 0 until one is told apart

    // The cover does not say which finger is which. macOS pinches with a thumb and three fingers only when one of the four is a
    // thumb (#1071), starts a two-finger pinch at once only then (#980), and does not count a resting thumb as a finger.
    // Of four or more the lowest is the thumb. Of fewer it is when it is APART or more below the next as one of them lands:
    // two fingers that scroll are closer, and scrolling stops when one is called a thumb. It stays the thumb until it lifts.
    // acidanthera/VoodooPS2 7eab4a344d90, VoodooPS2Elan.cpp:2064, has the rule for four; libinput 1.28.1,
    // evdev-mt-touchpad-thumb.c:29 and :373, the one for fewer.
    void findThumb(const Contacts &before, int apart) {
        unsigned fingers = 0, lowest = 0;
        int y[2] = {-1, -1};
        bool landed = false;
        for (unsigned i = 0; i < slotCount; ++i) {
            if (!slots[i].down() || slots[i].palm()) continue;
            ++fingers;
            landed |= !before.slots[i].down();
            if (slots[i].y > y[0]) { y[1] = y[0]; y[0] = slots[i].y; lowest = i; }
            else if (slots[i].y > y[1]) y[1] = slots[i].y;
        }
        thumb = fingers ? before.thumb : 0;
        if (thumb && slots[thumb - 1].down() && before.slots[thumb - 1].down()) return;
        if (fingers >= 4 || (fingers >= 2 && landed && y[0] - y[1] >= apart)) thumb = uint8_t(lowest + 1);
    }

    Contacts released() const {
        Contacts result = *this;
        result.buttons = 0;
        for (auto &s : result.slots) s.flags = 0;
        return result;
    }

    bool occupied() const {
        for (const auto &s : slots)
            if (s.down()) return true;
        return buttons & 3;
    }

    template<class Publish>
    bool update(const uint8_t *p, unsigned length, Publish publish) {
        if (length < 2) return false;
        unsigned records = p[length - 2];
        if (records > slotCount || length < 5 * records + 2) return false;
        buttons = p[length - 1];
        unsigned transitions = 0;
        for (unsigned i = 0; i < records; ++i, p += 5) {
            unsigned id = p[0] >> 4;
            if (id >= slotCount) continue;
            auto &s = slots[id];
            bool down = p[0] & 2;
            if (s.down() != down) {
                // A second transition on this slot needs a separate HID frame.
                if (transitions & (1u << id)) {
                    publish(*this);
                    transitions = 0;
                }
                transitions |= 1u << id;
            }
            if (down) {
                s.x = little16(p + 1);
                s.y = little16(p + 3);
            }
            s.flags = p[0] & 15;
        }
        publish(*this);
        return true;
    }
};
// The cover's cmd=3 payload carries the touchpad IC's 16-bit 100 us scan time
// right before (records, buttons) when length == 5 * records + 4 (MCU 0x40ce30,
// HID usage 0x0d/0x56). Shorter 5 * records + 2 payloads carry no scan time.
inline bool touchScanTime(const uint8_t *p, unsigned length, uint16_t &out) {
    if (length < 4) return false;
    const unsigned records = p[length - 2];
    if (records > Contacts::slotCount || length != 5 * records + 4) return false;
    out = uint16_t(little16(p + 5 * records));
    return true;
}
}
