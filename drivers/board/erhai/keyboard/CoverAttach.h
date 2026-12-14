// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
namespace erhaiwire {
// Combines live pogo attach state with an optional development-only override (-1 hardware, 0 detached, 1 attached).
struct AttachState {
    bool hardware = false;
    int overrideState = -1;
    bool publishedKnown = false;
    bool published = false;

    bool effective() const { return overrideState >= 0 ? (overrideState != 0) : hardware; }

    bool setHardware(bool attached) {
        hardware = attached;
        return consumeChange();
    }

    bool setOverride(int sim) {
        if (sim < -1 || sim > 1) return false;
        overrideState = sim;
        return true;
    }

    bool consumeChange() {
        const bool now = effective();
        if (publishedKnown && now == published) return false;
        publishedKnown = true;
        published = now;
        return true;
    }
};

// Supply-off attach sensing on the line the cover pulls low, with the sample counts and periods of the Linux driver
// (oneplus-pogo-keyboard.c POGO_KB_DETECT_*, POGO_KB_RECHECK_*, after the vendor's pogo_keyboard).
// A connection that failed on our side waits for new evidence: the cover taken off, or a hall change.
struct AttachSense {
    enum Event { none, attach, detach };
    bool recheck = false, blocked = false;
    unsigned lows = 0, highs = 0;
    unsigned periodMs() const { return recheck ? 50 : 20; }
    Event sample(bool low) {
        if (low) {
            highs = 0;
            if (lows < 12) ++lows;
        } else {
            lows = 0;
            if (highs < 20) ++highs;
            if (highs >= (recheck ? 20u : 3u)) {
                recheck = blocked = false;
                return detach;
            }
        }
        return !blocked && lows >= (recheck ? 12u : 6u) ? attach : none;
    }
    void reset() { recheck = false; lows = highs = 0; }
    void poweredOff() { recheck = true; lows = highs = 0; }
    void failed() { poweredOff(); blocked = true; }
    void evidence() { blocked = false; }
};

// Remembers an explicit user touchpad toggle-off (0x3b/0x0c) across cover sleep/wake cycles;
// cleared on physical disconnect so a newly attached cover defaults to enabled.
struct TouchpadPolicy {
    bool userDisabled = false;

    void onDisconnect() { userDisabled = false; }

    // 0x3b/0x0c reports come from the cover's physical touchpad toggle key (1 = disabled, 0 = enabled).
    void onUserToggle(int disabledState) {
        if (disabledState == 0 || disabledState == 1)
            userDisabled = (disabledState == 1);
    }

    bool shouldAutoEnable(bool knownAwake, bool alreadySent) const {
        return knownAwake && !alreadySent && !userDisabled;
    }
};
}
