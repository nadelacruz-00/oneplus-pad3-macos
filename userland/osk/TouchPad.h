// SPDX-License-Identifier: BSD-2-Clause-Patent
// The trackpad the touch keyboard turns into, where its parts are and what fingers on them do: plain C, so the host tests cover it.
#pragma once
#include <math.h>
#include "TouchKeys.h"

#ifdef __cplusplus
extern "C" {
#endif

// The surface, and below it in the last row of the keys the two buttons, the way back to the keys and the hide key.
typedef enum { kPadSurface, kPadLeft, kPadRight, kPadKeys, kPadHide, kPadParts } PadPart;

static inline TouchRect pad_rect(PadPart part, float width, float height) {
    static const uint8_t edges[] = {0, 0, 28, 56, 60, kTouchRowQuarters};
    const float top = height * (kTouchRows - 1) / kTouchRows, quarter = width / kTouchRowQuarters;
    const TouchRect surface = {0, 0, width, top};
    const TouchRect key = {edges[part] * quarter, top, (edges[part + 1] - edges[part]) * quarter, height - top};
    return part == kPadSurface ? surface : key;
}

static inline PadPart pad_hit(float x, float y, float width, float height) {
    unsigned part = kPadSurface;
    for (; part < kPadParts; ++part) {
        const TouchRect r = pad_rect((PadPart)part, width, height);
        if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) break;
    }
    return (PadPart)part;
}

// A mouse (HID 1.11, appendix E.10) with two buttons and 16 bits each way.
typedef struct __attribute__((packed)) {
    uint8_t buttons;
    int16_t x, y;
} PadReport;

static const uint8_t kPadDescriptor[] = {
    0x05, 0x01,                    // Usage Page (Generic Desktop)
    0x09, 0x02,                    // Usage (Mouse)
    0xa1, 0x01,                    // Collection (Application)
    0x09, 0x01,                    //   Usage (Pointer)
    0xa1, 0x00,                    //   Collection (Physical)
    0x05, 0x09,                    //     Usage Page (Button)
    0x19, 0x01, 0x29, 0x02,        //     Usage Minimum (1), Maximum (2)
    0x15, 0x00, 0x25, 0x01,        //     Logical Minimum (0), Maximum (1)
    0x75, 0x01, 0x95, 0x02,        //     Report Size (1), Count (2)
    0x81, 0x02,                    //     Input (Data, Variable, Absolute)
    0x75, 0x06, 0x95, 0x01,        //     Report Size (6), Count (1)
    0x81, 0x01,                    //     Input (Constant)
    0x05, 0x01,                    //     Usage Page (Generic Desktop)
    0x09, 0x30, 0x09, 0x31,        //     Usage (X), Usage (Y)
    0x16, 0x01, 0x80,              //     Logical Minimum (-32767)
    0x26, 0xff, 0x7f,              //     Logical Maximum (32767)
    0x75, 0x10, 0x95, 0x02,        //     Report Size (16), Count (2)
    0x81, 0x06,                    //     Input (Data, Variable, Relative)
    0xc0, 0xc0,                    // End Collections
};

// Counts to a point a finger moves. The system takes a mouse that does not tell for one of 400 to an inch (IOHIDFamily
// IOHIDPointerScrollFilter.h, kDefaultPointerResolutionFixed), and an inch of the panel has 157 points at its default size. The
// rest is the system's own acceleration, and the tracking speed the user has set.
static const float kPadCounts = 2.5f;
// Until fingers have moved so many points, 1.3 mm, or stayed so many seconds, they may tap and nothing else moves: libinput's
// DEFAULT_TAP_MOVE_THRESHOLD and DEFAULT_TAP_TIMEOUT_PERIOD (evdev-mt-touchpad-tap.c).
static const float kPadTap = 8;
static const double kPadTapTime = 0.18;

// What the fingers do. How many there were at once decides until all have lifted: one moves the pointer, two scroll.
typedef struct {
    uint8_t held;     // buttons with a finger on them: bit 0 the left one, bit 1 the right one
    uint8_t fingers;  // on the surface
    uint8_t most;
    bool moves;       // they no longer tap
    double since;
    float x, y;       // points not sent yet
} PadState;

static inline uint8_t pad_button(PadPart part) {
    return part == kPadLeft ? 1 : part == kPadRight ? 2 : 0;
}

static inline void pad_down(PadState *s, PadPart part, double now) {
    s->held |= pad_button(part);
    if (part != kPadSurface) return;
    if (!s->fingers++) {
        s->most = 0;
        s->moves = false;
        s->since = now;
    }
    if (s->most < s->fingers) s->most = s->fingers;
    s->x = s->y = 0;
}

// The button that is clicked by it: by a tap the left one, with two fingers the right one.
static inline uint8_t pad_up(PadState *s, PadPart part, double now) {
    s->held &= (uint8_t)~pad_button(part);
    if (part != kPadSurface || --s->fingers) return 0;
    return s->moves || now - s->since >= kPadTapTime || s->most > 2 ? 0 : s->most;
}

// One of the fingers on the surface moved by so much.
static inline void pad_move(PadState *s, float x, float y, double now) {
    if (s->fingers != s->most) return;
    s->x += x / s->fingers;
    s->y += y / s->fingers;
    if (s->moves || (hypotf(s->x, s->y) < kPadTap && now - s->since < kPadTapTime)) return;
    s->moves = true;
    s->x = s->y = 0;
}

typedef struct {
    int16_t x, y;
} PadSteps;

// The whole steps, SCALE of them to a point, that FINGERS have gone; the rest stays for the next time.
static inline PadSteps pad_take(PadState *s, unsigned fingers, float scale) {
    PadSteps steps = {0, 0};
    if (!s->moves || s->most != fingers) return steps;
    steps.x = (int16_t)(s->x * scale);
    steps.y = (int16_t)(s->y * scale);
    s->x -= steps.x / scale;
    s->y -= steps.y / scale;
    return steps;
}

#ifdef __cplusplus
}
#endif
