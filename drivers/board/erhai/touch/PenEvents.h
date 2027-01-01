// SPDX-License-Identifier: BSD-2-Clause-Patent
// What the desktop gets of the pen: one frame in, the tablet and mouse events of it out. Kernel independent, so that
// tests/pen-events.cpp runs it on the host; ErhaiPenService packs and dispatches the events.
#ifndef ERHAI_TOUCH_PEN_EVENTS_H
#define ERHAI_TOUCH_PEN_EVENTS_H

#include "PenFrame.h"

namespace erhaitouch::stylus {

// How far a tap wanders, and the next of a double-click lands beside it: 8 dp of 1/160 inch (Android ViewConfiguration.java,
// TOUCH_SLOP), 1.27 mm, on a panel of 33920 units over 274 mm.
constexpr int32_t kTapSlop = 157;

struct PenEvent {
    enum Kind : uint8_t { Enter, Leave, Move, Down, Drag, Up } kind;
    bool eraser, right;
    uint16_t press;     // the number a down shares with its drags and its up
    int32_t clicks;     // 0 once the press wandered: a stroke, not a click
    PenSample sample;   // in the panel's axes
};

class PenTracker {
    PenSample last{};
    PanelPoint tap{};
    uint64_t tapMs = 0;
    int32_t clicks = 0;
    uint16_t press = 0;
    bool near = false, down = false, eraser = false, right = false;

    PenEvent event(PenEvent::Kind kind) const { return {kind, eraser, right, press, clicks, last}; }
    bool beside() const {
        const int32_t dx = last.point.x - tap.x, dy = last.point.y - tap.y;
        return dx <= kTapSlop && dx >= -kTapSlop && dy <= kTapSlop && dy >= -kTapSlop;
    }

public:
    template<class Emit> void frame(const PenSample &sample, uint64_t nowMs, uint32_t clickMs, Emit emit) {
        const bool tip = sample.axes.flags & kTip, barrel = sample.axes.flags & kBarrel;
        const bool rubber = sample.axes.flags & kEraser;
        if (rubber != eraser) {
            leave(emit);
            clicks = 0;
        }
        last = sample;
        if (!near) {
            near = true;
            eraser = rubber;
            emit(event(PenEvent::Enter));
        }
        if (down) {
            down = tip;
            if (!beside()) clicks = 0;
            emit(event(tip ? PenEvent::Drag : PenEvent::Up));
        } else if (tip) {
            clicks = clicks && barrel == right && nowMs - tapMs < clickMs && beside() ? clicks + 1 : 1;
            down = true;
            right = barrel;
            press = press % INT16_MAX + 1;
            tap = last.point;
            tapMs = nowMs;
            emit(event(PenEvent::Down));
        } else {
            emit(event(PenEvent::Move));
        }
    }

    // False when the pen was not near.
    template<class Emit> bool leave(Emit emit) {
        if (!near) return false;
        last.axes.flags = 0;
        last.axes.pressure = 0;
        if (down) emit(event(PenEvent::Up));
        emit(event(PenEvent::Leave));
        near = down = false;
        return true;
    }
};

// IOHIDFamily@777ccd969884 IOHIDEventService.cpp:2006-2007 scales 16.16 degrees over +/-90.
// Keep the final arithmetic shift so negative fractions round down.
constexpr int16_t tabletTilt(int32_t degrees) {
    const int64_t fixed = int64_t(degrees) * (1 << 16);
    return int16_t((fixed * INT16_MAX / 90) >> 16);
}

// The bits of the float value/max, 0..1: the kernel is built without floating point.
constexpr uint32_t unitFloat(uint32_t value, uint32_t max) {
    if (!value) return 0;
    if (value >= max) return 0x3f800000;
    unsigned shift = 23;
    while (((uint64_t(value) << shift) / max) >> 23 == 0) ++shift;
    return ((150 - shift) << 23) | (uint32_t((uint64_t(value) << shift) / max) & 0x7fffff);
}

}  // namespace erhaitouch::stylus
#endif
