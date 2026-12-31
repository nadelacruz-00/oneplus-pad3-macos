// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host tests for the choice of the on-screen keyboard and HID keyboard classification.
#include "../OskPolicy.h"
#include <cassert>
#include <cstdio>
#include <initializer_list>
#include <vector>

static void testDeviceClassification() {
    // Non-keyboard HID devices and boundary usages are ignored.
    assert(!erhai_osk_is_external_keyboard(false, 0x046d, 0xc52b, "USB", 1u, 2u, true));
    assert(!erhai_osk_is_external_keyboard(false, 0x05ac, 0x024f, "USB", 0u, 0u, true));
    assert(!erhai_osk_is_external_keyboard(false, 0x05ac, 0x024f, "USB", 0u, 6u, true));
    assert(!erhai_osk_is_external_keyboard(false, 0x05ac, 0x024f, "USB", 1u, 0u, true));
    assert(!erhai_osk_is_external_keyboard(false, 0x05ac, 0x024f, "USB", 1u, 7u, true));   // Keypad (not Keyboard)
    assert(!erhai_osk_is_external_keyboard(false, 0x05ac, 0x024f, "USB", 2u, 6u, true));   // Non-Generic-Desktop page
    assert(!erhai_osk_is_external_keyboard(false, 0x05ac, 0x024f, "USB", 6u, 1u, true));   // Swapped page/usage

    // The tablet's own HID services (cover, buttons, USB debug HID, touch screen, stylus) publish Built-In.
    assert(!erhai_osk_is_external_keyboard(true, 0x22d9, 0x3869, "Serial", 1u, 6u, true));
    assert(!erhai_osk_is_external_keyboard(true, 0x1af4, 0x5055, "USB", 1u, 6u, true));
    assert(!erhai_osk_is_external_keyboard(true, 0x1234, 0x5678, "SPI", 1u, 6u, true));
    // Built-In wins over transport and vendor.
    assert(!erhai_osk_is_external_keyboard(true, 0x05ac, 0x029c, "Bluetooth", 1u, 6u, true));
    // A program's keyboard is not one to type on: an IOHIDUserDevice, and Karabiner's DriverKit one, which has no transport (#1133).
    assert(!erhai_osk_is_external_keyboard(false, 0x05ac, 0x024f, "Virtual", 1u, 6u, true));
    assert(!erhai_osk_is_external_keyboard(false, 0x16c0, 0x27db, "", 1u, 6u, true));
    assert(!erhai_osk_is_external_keyboard(false, 0x16c0, 0x27db, nullptr, 1u, 6u, true));

    // Non-keyboard PrimaryUsage values (e.g. BLE styluses, mice, pointers, gamepads,
    // consumer remotes, and digitizers) are rejected by the primary-usage gate.
    assert(!erhai_osk_is_external_keyboard(false, 0x22d9, 0x386a, "Bluetooth Low Energy", 1u, 2u, true));  // OnePlus Pencil Pro
    assert(!erhai_osk_is_external_keyboard(false, 0x046d, 0xb034, "Bluetooth Low Energy", 1u, 2u, true));  // BLE Mouse
    assert(!erhai_osk_is_external_keyboard(false, 0x046d, 0xb034, "Bluetooth Low Energy", 1u, 1u, true));  // Pointer
    assert(!erhai_osk_is_external_keyboard(false, 0x054c, 0x0ce6, "Bluetooth", 1u, 5u, true));             // Gamepad
    assert(!erhai_osk_is_external_keyboard(false, 0x0000, 0x0000, "Bluetooth Low Energy", 12u, 1u, true)); // Consumer Control
    assert(!erhai_osk_is_external_keyboard(false, 0x056a, 0x037a, "USB", 13u, 2u, true));                  // Digitizer / Pen

    // Real external USB and Bluetooth keyboards with primary usage (1, 6) count, whatever their vendor.
    assert(erhai_osk_is_external_keyboard(false, 0x05ac, 0x024f, "USB", 1u, 6u, true));
    assert(erhai_osk_is_external_keyboard(false, 0x3434, 0x0404, "Bluetooth Low Energy", 1u, 6u, true));   // BLE keyboard
    assert(erhai_osk_is_external_keyboard(false, 0x046d, 0xb35b, "BluetoothLowEnergy", 1u, 6u, true));
    assert(erhai_osk_is_external_keyboard(false, 0x1af4, 0x0001, "USB", 1u, 6u, true));
    assert(erhai_osk_is_external_keyboard(false, 0x05ac, 0x029c, "Bluetooth", 1u, 6u, true));
    // The cover, attached or over Bluetooth, is ErhaiKeyboard's to report.
    for (const char *transport : {"Serial", "Bluetooth", "Bluetooth Low Energy"})
        assert(!erhai_osk_is_external_keyboard(false, 0x22d9, 0x3869, transport, 1u, 6u, true));
    // The first OnePlus Pencil calls itself a keyboard.
    assert(!erhai_osk_is_external_keyboard(false, 0x330a, 0x0001, "Bluetooth Low Energy", 1u, 6u, false));
}

static void testLetters() {
    const auto types = [](std::initializer_list<uint8_t> d) { return erhai_osk_types_letters(d.begin(), d.size()); };
    // The first OnePlus Pencil: five slots for F21 alone (#669).
    assert(!types({0x05, 1, 0x09, 6, 0xa1, 1, 0x85, 2, 0x95, 5, 0x75, 8, 0x15, 0, 0x25, 0x70, 0x05, 7, 0x19, 0x70, 0x29, 0x70, 0x81, 0, 0xc0}));
    // The boot keyboard of HID 1.11, appendix E.6: modifiers, LEDs, then six slots for the keys 0 to 101.
    assert(types({0x05, 1, 0x09, 6, 0xa1, 1, 0x05, 7, 0x19, 0xe0, 0x29, 0xe7, 0x15, 0, 0x25, 1, 0x75, 1, 0x95, 8, 0x81, 2,
                  0x95, 5, 0x05, 8, 0x19, 1, 0x29, 5, 0x91, 2, 0x95, 6, 0x75, 8, 0x25, 0x65, 0x05, 7, 0x19, 0, 0x29, 0x65, 0x81, 0, 0xc0}));
    assert(types({0x05, 7, 0x19, 4, 0x2a, 0xff, 0, 0x81, 2}));     // a bit for each key, two-byte maximum
    assert(types({0x05, 7, 0x09, 4, 0x81, 2}));
    assert(!types({0x05, 7, 0x19, 0, 0x29, 0x65, 0x91, 0}));       // an output is not a key
    assert(!types({0x05, 9, 0x19, 1, 0x29, 5, 0x81, 2}));          // mouse buttons 1 to 5
    assert(!types({0x05, 7, 0x19, 0, 0x2a, 0xff}));                // cut short
    assert(!types({}));
    // Logitech's M585 mouse (#831): keys 0 to 164 and no light. With lights it is a keyboard that has a touchpad.
    std::vector<uint8_t> m585 = {
        5, 1, 9, 6, 0xa1, 1, 0x85, 1, 5, 7, 0x19, 0xe0, 0x29, 0xe7, 0x15, 0, 0x25, 1, 0x75, 1,
        0x95, 8, 0x81, 2, 0x95, 6, 0x75, 8, 0x15, 0, 0x26, 0xa4, 0, 5, 7, 0x19, 0, 0x2a, 0xa4, 0,
        0x81, 0, 0xc0, 5, 1, 9, 2, 0xa1, 1, 0x85, 2, 9, 1, 0xa1, 0, 0x95, 0x10, 0x75, 1, 0x15,
        0, 0x25, 1, 5, 9, 0x19, 1, 0x29, 0x10, 0x81, 2, 5, 1, 0x16, 1, 0xf8, 0x26, 0xff, 7, 0x75,
        0x0c, 0x95, 2, 9, 0x30, 9, 0x31, 0x81, 6, 0x15, 0x81, 0x25, 0x7f, 0x75, 8, 0x95, 1, 9, 0x38, 0x81,
        6, 0x95, 1, 5, 0x0c, 0x0a, 0x38, 2, 0x81, 6, 0xc0, 0xc0, 6, 0x43, 0xff, 0x0a, 2, 2, 0xa1, 1,
        0x85, 0x11, 0x75, 8, 0x95, 0x13, 0x15, 0, 0x26, 0xff, 0, 9, 2, 0x81, 0, 9, 2, 0x91, 0, 0xc0};
    assert(!erhai_osk_types_letters(m585.data(), m585.size()));
    for (const uint8_t b : {0x05, 8, 0x19, 1, 0x29, 5, 0x91, 2}) m585.push_back(b);
    assert(erhai_osk_types_letters(m585.data(), m585.size()));
}

// On a desktop: ours by its icon beside a real keyboard, by a finger too without one, and the system's when ours is not there.
static void testDesktop() {
    for (unsigned bits = 0; bits < 128; ++bits) {
        const bool switchControl = bits & 1, keyboard = bits & 2, unknown = bits & 4, device = bits & 8, seen = bits & 16, waiting = bits & 32;
        const ErhaiOskFacts now = {switchControl, keyboard, unknown, false, device, seen, waiting, bits & 64 ? ERHAI_OSK_SYSTEM : ERHAI_OSK_NOTHING};
        const ErhaiOskTarget target = erhai_osk_target(now);
        if (switchControl || (unknown && !keyboard)) assert(target.touch == ERHAI_OSK_AWAY && target.system == ERHAI_OSK_LEAVE);
        else if (keyboard) assert(target.touch == ERHAI_OSK_MANUAL && target.system == ERHAI_OSK_OFF);
        else assert(target.touch == ERHAI_OSK_AUTO && target.system == (device || waiting ? ERHAI_OSK_OFF : ERHAI_OSK_ON));
        assert(erhai_osk_still_asked(now) == ERHAI_OSK_NOTHING);
    }
}

// erhai-osk, ErhaiTouchKeyboard and the two numbers between them, from the locking of the screen on.
struct Tablet {
    bool shows;    // ErhaiTouchKeyboard's window comes before the lock screen
    bool answers;  // its process is not stuck
    bool hidden = false;  // by its hide key, and no finger came since
    bool locked = true, word = true, session = false;  // the session says so later than loginwindow
    ErhaiOskFacts facts = {};
    uint64_t mode = 0, answer = 0, time = 0;
    ErhaiOskRise ours = {};
    ErhaiOskState system = ERHAI_OSK_LEAVE;

    void decide() {
        facts.loginOrLocked = erhai_osk_is_locked(word, session);
        facts.touchSeen = mode && answer == mode;
        facts.asked = erhai_osk_still_asked(facts);
        const ErhaiOskMode touch = erhai_osk_target(facts).touch;
        if (!mode || (mode & ERHAI_OSK_MODE_BITS) != touch) {
            mode = ++time * (ERHAI_OSK_MODE_BITS + 1) | touch;
            facts.touchSeen = false;
            facts.waiting = facts.touchDevice;
        }
        system = erhai_osk_target(facts).system;
    }

    void tell() {
        if (!facts.touchDevice || !answers) return;
        const uint64_t said = erhai_osk_answer(&ours, mode, ours.up && shows);
        if (!said) return;
        answer = said;
        facts.asked = erhai_osk_heard(facts.asked, mode, answer);
    }

    // Until nobody has anything left to say and nothing is waited for: the cover, and then a mode that comes of it.
    void settle() {
        for (;;) {
            for (unsigned i = 0; i < 3; ++i) {
                decide();
                if (facts.touchDevice && answers) erhai_osk_set_mode(&ours, ErhaiOskMode(mode & ERHAI_OSK_MODE_BITS));
                tell();
            }
            decide();
            if (!facts.waiting && !facts.coverUnknown) return;
            facts.waiting = facts.coverUnknown = false;
        }
    }

    void finger() {
        if (facts.touchDevice && answers) {
            hidden = false;
            erhai_osk_touched(&ours, true);
        }
        tell();
        settle();
    }

    // There is a keyboard on the screen: the system's is on, or the window of ours is seen.
    bool typing() const {
        return system == ERHAI_OSK_ON || (facts.touchDevice && answers && ours.up && shows);
    }

    void check() const {
        // Without a real keyboard there is one, unless it was hidden just now. Beside one it stays out of the way.
        if (locked && !facts.keyboard && !hidden) assert(typing());
        // With one, or hidden: a finger brings it.
        Tablet touched = *this;
        touched.finger();
        if (locked) assert(touched.typing());
    }

    void step(unsigned what) {
        switch (what) {
            case 0: finger(); break;
            case 1:  // the hide key
                if (!(ours.up && shows && facts.touchDevice && answers && locked)) return;
                hidden = true;
                erhai_osk_put(&ours, false);
                tell();
                break;
            case 2:  // the screenshot keys
                hidden = false;
                facts.asked = facts.asked == ERHAI_OSK_SYSTEM ? ERHAI_OSK_UP : ERHAI_OSK_SYSTEM;
                break;
            case 3:  // a keyboard comes or goes
                hidden = false;
                facts.keyboard = !facts.keyboard;
                break;
            case 4:  // ErhaiTouchKeyboard ends, or starts
                facts.touchDevice = !facts.touchDevice;
                facts.waiting = false;
                if (facts.touchDevice) mode = 0, ours = {};
                break;
            case 5:  // the display wakes, and the window comes before the lock screen no more, or again
                shows = !shows;
                tell();
                break;
            case 6:  // unlocked, with the focus in a text, and locked again
                hidden = false;
                locked = word = !locked;
                session = false;
                erhai_osk_focus(&ours, true);
                break;
            case 7:  // another user's session was in front, which ends with loginwindow's word that this one is unlocked
                word = false;
                session = locked;
                break;
        }
        settle();
        // Unlocking raises nothing.
        if (what == 6 && !locked && facts.touchDevice && answers) assert(!ours.up);
    }

    void explore(unsigned depth) const {
        check();
        for (unsigned what = 0; depth && what < 8; ++what) {
            Tablet next = *this;
            next.step(what);
            next.explore(depth - 1);
        }
    }
};

// Nobody is locked out (#1138): through every order of what can happen at a locked screen, whatever is believed of a real keyboard.
static void testLocked() {
    for (unsigned bits = 0; bits < 64; ++bits) {
        Tablet tablet = {bool(bits & 1), bool(bits & 2)};
        // As the desktop left it.
        tablet.ours.mode = ERHAI_OSK_AUTO;
        tablet.ours.up = tablet.ours.text = bits & 4;
        tablet.facts.keyboard = bits & 8;
        tablet.facts.coverUnknown = bits & 16;
        tablet.facts.touchDevice = bits & 32;
        tablet.settle();
        // A keyboard that is there keeps ours down, and the system's too while ours waits for a finger.
        if (tablet.facts.keyboard && tablet.facts.touchDevice && tablet.answers) assert(!tablet.ours.up && tablet.system == ERHAI_OSK_OFF);
        tablet.explore(4);
    }
    // The window goes behind the lock screen without anything else happening: the next finger finds out.
    Tablet tablet = {true, true};
    tablet.facts.touchDevice = true;
    tablet.settle();
    assert(tablet.system == ERHAI_OSK_OFF && tablet.typing());
    tablet.shows = false;
    tablet.finger();
    assert(tablet.system == ERHAI_OSK_ON);
    // An answer to an earlier mode asks for nothing.
    assert(erhai_osk_heard(ERHAI_OSK_NOTHING, 16 | ERHAI_OSK_FINGER, 8 | ERHAI_OSK_ALWAYS) == ERHAI_OSK_NOTHING);
}

static void testRise() {
    ErhaiOskRise k = {};
    // Nothing but a finger raises it on a desktop: not the cover coming off, a Bluetooth keyboard going to sleep, or the unlocking
    // of the screen, with the focus in a text.
    erhai_osk_focus(&k, true);
    for (const auto before : {ERHAI_OSK_AWAY, ERHAI_OSK_MANUAL, ERHAI_OSK_FINGER, ERHAI_OSK_ALWAYS}) {
        erhai_osk_set_mode(&k, before);
        erhai_osk_set_mode(&k, ERHAI_OSK_AUTO);
        assert(!k.up);
    }
    erhai_osk_put(&k, true);
    // It stays from field to field and goes with the last one.
    erhai_osk_left(&k);
    assert(k.up);
    erhai_osk_focus(&k, false);
    erhai_osk_left(&k);
    assert(!k.up);
    // By its icon it is up outside of a text, also beside a real keyboard.
    erhai_osk_set_mode(&k, ERHAI_OSK_MANUAL);
    erhai_osk_put(&k, true);
    erhai_osk_left(&k);
    assert(k.up);
    erhai_osk_set_mode(&k, ERHAI_OSK_AUTO);
    assert(!k.up);
}

// The caret of a text whose first line is at 107 to 123, and none.
static const ErhaiOskRect kCaret = {110, 107, 1, 16}, kNone = {};

// A tap at that place with everything else as in a text, to change one thing of.
static ErhaiOskLook tapAt(const ErhaiOskRise &k, double x, double y) {
    return {k.finger, x, y, true, true, true, false, kCaret};
}

// What ErhaiTouchKeyboard does with a look, PLACE being the application's answer. ASKED tells whether it was needed.
static bool raises(ErhaiOskRise k, ErhaiOskLook now, ErhaiOskPlace place, bool *asked = nullptr) {
    const bool done = erhai_osk_looked(&k, now, ERHAI_OSK_UNASKED);
    assert(done || !k.up);
    if (asked) *asked = !done;
    if (!done) assert(erhai_osk_looked(&k, now, place));
    return k.up;
}

// The focus was in the text before the finger, or came after it.
static ErhaiOskRise touchedText(bool comes = false) {
    ErhaiOskRise k = {};
    erhai_osk_set_mode(&k, ERHAI_OSK_AUTO);
    erhai_osk_focus(&k, !comes);
    erhai_osk_touched(&k, true);
    if (comes) erhai_osk_focus(&k, true);
    return k;
}

// On a desktop only a finger in a text raises the keyboard (#1129). Every place of the finger with everything that is seen of it.
static void testLook() {
    for (const auto place : {ERHAI_OSK_IN_TEXT, ERHAI_OSK_BESIDE_TEXT, ERHAI_OSK_UNTOLD})
        for (double x = 5; x < 300; x += 5)
            for (double y = 5; y < 400; y += 5)
                for (unsigned bits = 0; bits < 64; ++bits) {
                    const bool comes = bits & 32;
                    const ErhaiOskRise k = touchedText(comes);
                    ErhaiOskLook now = tapAt(k, x, y);
                    now.stays = bits & 1;
                    now.lifted = bits & 2;
                    now.inside = bits & 4;
                    now.selection = bits & 8;
                    if (bits & 16) now.caret = kNone;
                    bool asked = false;
                    const bool up = raises(k, now, place, &asked);
                    const bool taps = now.stays && (comes || (now.lifted && !now.selection));
                    const bool atCaret = !(bits & 16) && x >= 100 && x <= 121 && y >= 97 && y <= 133;
                    const bool onLine = !(bits & 16) && y >= 85 && (y <= 145 || comes);
                    assert(up == (taps && (atCaret || place == ERHAI_OSK_IN_TEXT ||
                                           (place == ERHAI_OSK_UNTOLD && now.inside && onLine))));
                    // No application is asked for what does not matter or the caret tells.
                    assert(asked == (taps && !atCaret));
                }
    // The box of a field, and those of xterm.js and Monaco, which draw the text themselves. A client may have no caret to tell.
    assert(erhai_osk_holds(300, 30, kCaret) && erhai_osk_holds(300, 30, kNone));
    assert(!erhai_osk_holds(0, 0, kCaret) && !erhai_osk_holds(1, 16, kCaret) && !erhai_osk_holds(300, 1, kCaret));
    assert(!erhai_osk_holds(0, 0, kNone));
}

// The same finger, and what came before and after it.
static void testFinger() {
    // In an empty text that has the focus already, where the caret does not move: told or not (#958, #1129).
    ErhaiOskRise k = touchedText();
    assert(raises(k, tapAt(k, 300, 300), ERHAI_OSK_IN_TEXT));
    assert(raises(k, tapAt(k, 300, 115), ERHAI_OSK_UNTOLD));
    // Hidden and tapped again.
    erhai_osk_put(&k, true);
    erhai_osk_put(&k, false);
    erhai_osk_touched(&k, true);
    assert(raises(k, tapAt(k, 300, 115), ERHAI_OSK_UNTOLD));
    // In the empty lower part of a web page's text, which Chromium does not tell of: only the tap that brings the focus there.
    k = touchedText(true);
    assert(raises(k, tapAt(k, 300, 300), ERHAI_OSK_UNTOLD));
    erhai_osk_touched(&k, true);
    assert(!raises(k, tapAt(k, 300, 300), ERHAI_OSK_UNTOLD));
    // On an icon that brings an application to the front, its text below the finger or not.
    k = touchedText(true);
    ErhaiOskLook now = tapAt(k, 300, 300);
    now.stays = false;
    assert(!raises(k, now, ERHAI_OSK_IN_TEXT));
    now = tapAt(k, 300, 300);
    now.inside = false;
    assert(!raises(k, now, ERHAI_OSK_UNTOLD));
    // The focus goes to whoever takes text, and is nobody's once the text's client has left; only a panel beside it has to wait.
    assert(erhai_osk_takes_focus(true, true) && erhai_osk_takes_focus(true, false) && erhai_osk_takes_focus(false, false));
    assert(!erhai_osk_takes_focus(false, true));
    // The focus comes to the text by itself, long after the finger.
    k = touchedText();
    erhai_osk_focus(&k, false);
    erhai_osk_unwatch(&k, k.finger);
    erhai_osk_focus(&k, true);
    assert(!k.entered && !raises(k, tapAt(k, 300, 115), ERHAI_OSK_UNTOLD) && !raises(k, tapAt(k, 300, 115), ERHAI_OSK_IN_TEXT));
    // The end of an earlier finger's time is not that of the last one. An answer may come after the end.
    k = touchedText();
    const unsigned earlier = k.finger;
    erhai_osk_touched(&k, true);
    erhai_osk_unwatch(&k, earlier);
    now = tapAt(k, 300, 115);
    assert(!erhai_osk_looked(&k, now, ERHAI_OSK_UNASKED));
    erhai_osk_unwatch(&k, k.finger);
    ErhaiOskRise late = k;
    assert(erhai_osk_looked(&late, now, ERHAI_OSK_IN_TEXT) && late.up);
    // But not after another finger, the hide key, the end of the focus or a real keyboard.
    for (const auto after : {+[](ErhaiOskRise *r) { erhai_osk_touched(r, true); }, +[](ErhaiOskRise *r) { erhai_osk_put(r, false); },
                             +[](ErhaiOskRise *r) { erhai_osk_focus(r, false); },
                             +[](ErhaiOskRise *r) { erhai_osk_set_mode(r, ERHAI_OSK_MANUAL); }}) {
        ErhaiOskRise other = k;
        after(&other);
        assert(erhai_osk_looked(&other, now, ERHAI_OSK_IN_TEXT) && !other.up);
    }
    // No finger, as with a mouse (#945), two of them, and one beside a real keyboard.
    ErhaiOskRise none = {};
    erhai_osk_set_mode(&none, ERHAI_OSK_AUTO);
    erhai_osk_focus(&none, true);
    assert(!raises(none, tapAt(none, 300, 115), ERHAI_OSK_IN_TEXT));
    erhai_osk_touched(&none, false);
    assert(!raises(none, tapAt(none, 300, 115), ERHAI_OSK_IN_TEXT));
    erhai_osk_set_mode(&none, ERHAI_OSK_MANUAL);
    erhai_osk_touched(&none, true);
    assert(!raises(none, tapAt(none, 300, 115), ERHAI_OSK_IN_TEXT));
}

// The system's keyboard through SEQUENCE: what is wanted, whether the preference is on, whether Assistive Control is
// running, and whether UAVirtualKeyboardSetEnabled has to be called.
struct Step {
    ErhaiOskState wanted;
    bool enabled, running, switches;
};

static void testSystemKeyboard() {
    const Step sequence[] = {
        {ERHAI_OSK_OFF, true, true, true},     // at startup with a keyboard attached, still on from the last session
        {ERHAI_OSK_OFF, true, true, false},    // the user opened it
        {ERHAI_OSK_OFF, false, false, false},  // and closed it
        {ERHAI_OSK_ON, false, false, true},    // the only way to type: neither preference nor process is on
        {ERHAI_OSK_ON, true, true, false},     // both preference and Assistive Control are now on
        {ERHAI_OSK_ON, true, false, true},     // virtualKeyboardOnOff is true (seeded or process exited), Assistive Control not running
        {ERHAI_OSK_ON, false, true, true},     // preference cleared while process still lingers
        {ERHAI_OSK_ON, false, false, true},    // the user closed it: it comes back
        {ERHAI_OSK_OFF, true, false, true},    // touch or physical keyboard arrives while preference is true and process not running
        {ERHAI_OSK_ON, true, true, false},     // back to system keyboard already running
        {ERHAI_OSK_OFF, false, true, true},    // touch or physical keyboard arrives while process lingers with preference already false
        {ERHAI_OSK_LEAVE, false, false, false},// Switch Control is on
        {ERHAI_OSK_LEAVE, true, false, false},
        {ERHAI_OSK_LEAVE, false, true, false},
        {ERHAI_OSK_LEAVE, true, true, false},
        {ERHAI_OSK_ON, false, false, true},
    };
    ErhaiOskState last = ERHAI_OSK_LEAVE;
    for (const Step &step : sequence)
        assert(erhai_osk_switches(&last, step.wanted, step.enabled, step.running) == step.switches);

    // Exhaustive truth table across all 3 x 3 x 2 x 2 = 36 (prev, wanted, enabled, running) combinations.
    for (const auto prev : {ERHAI_OSK_LEAVE, ERHAI_OSK_ON, ERHAI_OSK_OFF}) {
        for (const auto wanted : {ERHAI_OSK_LEAVE, ERHAI_OSK_ON, ERHAI_OSK_OFF}) {
            for (const bool enabled : {false, true}) {
                for (const bool running : {false, true}) {
                    ErhaiOskState st = prev;
                    const bool wantSwitch = wanted == ERHAI_OSK_ON
                                                ? !(enabled && running)
                                                : (wanted == ERHAI_OSK_OFF && prev != ERHAI_OSK_OFF && (enabled || running));
                    assert(erhai_osk_switches(&st, wanted, enabled, running) == wantSwitch);
                    assert(st == wanted);
                }
            }
        }
    }
}

int main() {
    testDeviceClassification();
    testLetters();
    testDesktop();
    testLocked();
    testRise();
    testLook();
    testFinger();
    testSystemKeyboard();
    std::puts("osk policy PASS");
    return 0;
}
