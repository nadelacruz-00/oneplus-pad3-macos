// SPDX-License-Identifier: BSD-2-Clause-Patent
// Copyright (c) 2026, Leo Zhang. All rights reserved.
// Origin: lenzhang/UniXNU-xiaomipad8pro@ba3f4c833e93e47a319d8a6668f6b2baf06d4311 (package/PianoTouch/tests/touch_native_host.cpp)
// Adapted for OnePlus Pad 2 Pro (erhai): board.toml panel geometry (TouchBoard.h), NT36536 direct
// landscape contact coordinates, native slot router, IOHIDEventDriver digitizer model and keyframe injector.
#include "TouchBoard.h"
#include "TouchNative.h"
#include "TouchScreenHid.h"
#include "TouchInject.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <utility>
#include <vector>

using namespace erhaitouch;
using namespace sm8750touch;

static constexpr int32_t kPanelW = int32_t(sm8750touchboard::panel_width);
static constexpr int32_t kPanelH = int32_t(sm8750touchboard::panel_height);

static int failures;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)

// Independent HID 1.11 item parser.
struct Coll {
    unsigned page, usage, type;  // 0 physical, 1 application, 2 logical
};
struct Field {
    unsigned report, bitOffset, bits, page, usage;
    int32_t lmin, lmax, pmin, pmax;
    unsigned unit;
    int unitExp;
    bool constant, relative;
    std::vector<Coll> path;
};
struct Parsed {
    std::vector<Field> fields;
    std::vector<Coll> apps;
    std::map<unsigned, unsigned> reportBits;
    bool ok = true;
};

static int32_t sx(uint32_t v, unsigned len) {
    if (len == 1) return int8_t(v);
    if (len == 2) return int16_t(v);
    return int32_t(v);
}

static Parsed parse(const uint8_t *d, unsigned n) {
    Parsed p;
    unsigned page = 0, size = 0, count = 0, id = 0, unit = 0;
    int32_t lmin = 0, lmax = 0, pmin = 0, pmax = 0;
    int unitExp = 0;
    std::vector<unsigned> usages;
    std::vector<Coll> stack;
    for (unsigned i = 0; i < n;) {
        const uint8_t b = d[i++];
        unsigned len = b & 3;
        if (len == 3) len = 4;
        if (i + len > n) { p.ok = false; break; }
        uint32_t v = 0;
        for (unsigned k = 0; k < len; ++k) v |= uint32_t(d[i + k]) << (8 * k);
        i += len;
        switch (b & 0xfc) {
        case 0x04: page = v; break;
        case 0x14: lmin = sx(v, len); break;
        case 0x24: lmax = sx(v, len); break;
        case 0x34: pmin = sx(v, len); break;
        case 0x44: pmax = sx(v, len); break;
        case 0x54: unitExp = (v & 8) ? int(v & 0xf) - 16 : int(v & 0xf); break;
        case 0x64: unit = v; break;
        case 0x74: size = v; break;
        case 0x84: id = v; break;
        case 0x94: count = v; break;
        case 0x08: usages.push_back(page << 16 | v); break;
        case 0xa0: {
            const unsigned u = usages.empty() ? 0 : usages.front();
            Coll c{u >> 16, u & 0xffff, v == 1 ? 1u : v == 2 ? 2u : 0u};
            if (stack.empty() && c.type == 1) p.apps.push_back(c);
            stack.push_back(c);
            usages.clear();
            break;
        }
        case 0xc0:
            if (stack.empty()) p.ok = false;
            else stack.pop_back();
            break;
        case 0x80:
            for (unsigned k = 0; k < count; ++k) {
                Field f{};
                f.report = id;
                f.bitOffset = p.reportBits[id];
                f.bits = size;
                const bool cst = (v & 1) != 0;
                const unsigned u = cst || usages.empty() ? 0 : usages[k < usages.size() ? k : usages.size() - 1];
                f.page = u >> 16;
                f.usage = u & 0xffff;
                f.lmin = lmin; f.lmax = lmax; f.pmin = pmin; f.pmax = pmax;
                f.unit = unit; f.unitExp = unitExp;
                f.constant = cst;
                f.relative = (v & 4) != 0;
                f.path = stack;
                p.fields.push_back(f);
                p.reportBits[id] += size;
            }
            usages.clear();
            break;
        default: p.ok = false; break;
        }
    }
    if (!stack.empty()) p.ok = false;
    return p;
}

static uint32_t getBits(const uint8_t *r, unsigned off, unsigned bits) {
    uint32_t v = 0;
    for (unsigned k = 0; k < bits; ++k)
        v |= uint32_t((r[(off + k) / 8] >> ((off + k) % 8)) & 1) << k;
    return v;
}

static void testDescriptor() {
    const Parsed p = parse(kScreenDescriptor.bytes, kScreenDescriptor.length);
    CHECK(p.ok);
    CHECK(p.apps.size() == 1 && p.apps[0].page == kPageDigitizer && p.apps[0].usage == kUsageTouchScreen);
    CHECK(p.reportBits.size() == 1 && p.reportBits.count(kScreenReportId) == 1);
    CHECK(p.reportBits.at(kScreenReportId) == 8 * (kScreenReportBytes - 1));
    unsigned slots = 0;
    for (unsigned s = 0; s < kScreenSlots; ++s) {
        unsigned tip = 0, range = 0, valid = 0, untouch = 0, id = 0, x = 0, y = 0;
        for (const Field &f : p.fields) {
            if (f.constant) continue;
            CHECK(f.path.size() == 2 && f.path[0].type == 1 && f.path[1].type == 2 &&
                  f.path[1].page == kPageDigitizer && f.path[1].usage == kUsageFinger);
            if (f.bitOffset / 48 != s) continue;
            const unsigned rel = f.bitOffset - 48 * s;
            CHECK(!f.relative);
            if (f.page == kPageDigitizer && f.usage == kUsageTipSwitch) {
                ++tip; CHECK(rel == 0 && f.bits == 1 && f.lmin == 0 && f.lmax == 1 && f.unit == 0);
            }
            if (f.page == kPageDigitizer && f.usage == kUsageInRange) {
                ++range; CHECK(rel == 1 && f.bits == 1 && f.lmax == 1);
            }
            if (f.page == kPageDigitizer && f.usage == kUsageTouchValid) {
                ++valid; CHECK(rel == 2 && f.bits == 1 && f.lmax == 1);
            }
            if (f.page == kPageDigitizer && f.usage == kUsageUntouch) {
                ++untouch; CHECK(rel == 3 && f.bits == 1 && f.lmax == 1);
            }
            if (f.page == kPageDigitizer && f.usage == kUsageContactId) {
                ++id; CHECK(rel == 8 && f.bits == 8 && f.lmin == 0 && f.lmax == 255 && f.unit == 0);
            }
            if (f.page == kPageGenericDesktop && f.usage == kUsageX) {
                ++x; CHECK(rel == 16 && f.bits == 16 && f.lmin == 0 && f.lmax == int32_t(kScreenMax) &&
                           f.pmin == 0 && f.pmax == int32_t(kScreenPhysW));
                CHECK(f.unit == 0x11 && f.unitExp == -2);
            }
            if (f.page == kPageGenericDesktop && f.usage == kUsageY) {
                ++y; CHECK(rel == 32 && f.bits == 16 && f.lmax == int32_t(kScreenMax) &&
                           f.pmax == int32_t(kScreenPhysH) && f.unit == 0x11 && f.unitExp == -2);
            }
        }
        CHECK(tip == 1 && range == 1 && valid == 1 && untouch == 1 && id == 1 && x == 1 && y == 1);
        slots += (tip == 1 && x == 1);
    }
    CHECK(slots == kScreenSlots);
    // Board.toml physical panel size: 274 x 193 mm (tenths of mm) over 3392 x 2400 active pixels.
    CHECK(kPanelW == 3392 && kPanelH == 2400);
    CHECK(kScreenPhysW == 2740 && kScreenPhysH == 1930);

    ScreenSlot sl[kScreenSlots] = {};
    sl[0] = ScreenSlot{uint8_t(kSlotTip | kSlotInRange | kSlotValid), 1, 0, uint16_t(kScreenMax)};
    sl[7] = ScreenSlot{uint8_t(kSlotTip | kSlotUntouch | kSlotValid), 8, uint16_t(kScreenMax), 12345};
    uint8_t r[kScreenReportBytes];
    CHECK(screenReport(sl, r) == kScreenReportBytes && r[0] == kScreenReportId);
    for (const Field &f : p.fields) {
        if (f.constant) { CHECK(getBits(r + 1, f.bitOffset, f.bits) == 0); continue; }
        const unsigned s = f.bitOffset / 48;
        const uint32_t v = getBits(r + 1, f.bitOffset, f.bits);
        if (f.usage == kUsageTipSwitch && f.page == kPageDigitizer) CHECK(v == ((sl[s].flags & kSlotTip) ? 1u : 0u));
        if (f.usage == kUsageInRange && f.page == kPageDigitizer) CHECK(v == ((sl[s].flags & kSlotInRange) ? 1u : 0u));
        if (f.usage == kUsageTouchValid && f.page == kPageDigitizer) CHECK(v == ((sl[s].flags & kSlotValid) ? 1u : 0u));
        if (f.usage == kUsageUntouch && f.page == kPageDigitizer) CHECK(v == ((sl[s].flags & kSlotUntouch) ? 1u : 0u));
        if (f.usage == kUsageContactId && f.page == kPageDigitizer) CHECK(v == sl[s].contact);
        if (f.usage == kUsageX && f.page == kPageGenericDesktop) CHECK(v == sl[s].x);
        if (f.usage == kUsageY && f.page == kPageGenericDesktop) CHECK(v == sl[s].y);
    }
    CHECK(screenScale(0, kPanelW) == 0 && screenScale(kPanelW - 1, kPanelW) == kScreenMax &&
          screenScale(-5, kPanelW) == 0 && screenScale(9999, kPanelW) == kScreenMax);
    CHECK(screenScale(1696, 3393) == kScreenMax / 2);
}

// Model of IOHIDEventDriver's digitizer collection dispatch rules.
enum : uint32_t { kMaskRange = 1, kMaskTouch = 2, kMaskPosition = 4, kMaskCancel = 0x80 };
struct Child {
    uint32_t index;
    bool finger, touch, range;
    uint32_t mask;
    double x, y;
};
struct Collection {
    std::vector<Child> children;
    bool touch = false, range = false;
};
struct DriverModel {
    struct Transducer { std::vector<const Field *> el; };
    struct State {
        bool byId;
        uint32_t index;
        bool touch = false, range = false;
        double x = 0, y = 0;
    };
    Parsed p;
    std::vector<Transducer> tr;
    std::vector<State> states;
    bool collectionDispatch = false;
    unsigned overloads = 0;
    DriverModel() : p(parse(kScreenDescriptor.bytes, kScreenDescriptor.length)) {
        std::map<std::pair<unsigned, unsigned>, unsigned> byColl;
        for (const Field &f : p.fields) {
            if (f.constant || f.usage == 0) continue;
            if (f.page == kPageDigitizer && f.usage == kUsageUntouch) collectionDispatch = true;
            int parent = -1;
            for (int k = int(f.path.size()) - 1; k >= 0; --k) {
                const Coll &c = f.path[k];
                if (c.page != kPageDigitizer) continue;
                if (c.type == 1 ? (c.usage >= 0x01 && c.usage <= 0x0e) : (c.usage >= 0x20 && c.usage <= 0x24)) {
                    parent = k; break;
                }
            }
            if (parent < 0) continue;
            const auto key = std::make_pair(unsigned(parent), f.bitOffset / 48);
            if (!byColl.count(key)) { byColl[key] = unsigned(tr.size()); tr.push_back({}); }
            tr[byColl[key]].el.push_back(&f);
        }
    }
    bool report(const uint8_t *r, Collection &out) {
        out = Collection{};
        bool any = false;
        for (const Transducer &t : tr) {
            bool touch = false, untouch = false, range = true, hasRange = false, valid = false, hasId = false;
            uint32_t id = 0;
            double x = 0, y = 0;
            for (const Field *f : t.el) {
                const uint32_t v = getBits(r + 1, f->bitOffset, f->bits);
                if (f->page == kPageGenericDesktop && f->usage == kUsageX) x = double(int32_t(v) - f->lmin) / (f->lmax - f->lmin);
                if (f->page == kPageGenericDesktop && f->usage == kUsageY) y = double(int32_t(v) - f->lmin) / (f->lmax - f->lmin);
                if (f->page != kPageDigitizer) continue;
                if (f->usage == kUsageContactId) { id = v; hasId = true; }
                if (f->usage == kUsageUntouch) untouch = v != 0;
                if (f->usage == kUsageTipSwitch) touch = v != 0;
                if (f->usage == kUsageInRange) { range = v != 0; hasRange = true; }
                if (f->usage == kUsageTouchValid) valid = v == 1;
            }
            if (!hasRange && (untouch || !touch)) range = false;
            State *st = nullptr, *backup = nullptr;
            for (State &s : states) {
                if (s.byId == hasId && s.index == id) { st = &s; break; }
                if (!s.touch) backup = &s;
            }
            if (!st) {
                if (backup) { st = backup; st->byId = hasId; st->index = id; st->range = false; st->x = st->y = 0; }
                else if (states.size() < tr.size()) { states.push_back(State{hasId, id}); st = &states.back(); }
            }
            if (!st) { ++overloads; continue; }
            uint32_t mask = 0;
            if (touch != st->touch) mask |= kMaskTouch;
            if (touch && untouch) mask |= kMaskCancel;
            if (range && (st->x != x || st->y != y)) mask |= kMaskPosition;
            if (range != st->range) mask |= kMaskRange;
            const bool drop = st->touch == touch && !touch && !range;
            if (range) { st->x = x; st->y = y; }
            st->touch = touch;
            st->range = range;
            if (drop) continue;
            out.children.push_back(Child{id, valid, touch, range, mask, x, y});
            out.touch = out.touch || touch;
            out.range = out.range || range;
            any = true;
        }
        return any;
    }
};

static void testDriverModel() {
    DriverModel m;
    CHECK(m.collectionDispatch);
    CHECK(m.tr.size() == kScreenSlots);
    for (const auto &t : m.tr) CHECK(t.el.size() == 7);

    ScreenSlot sl[kScreenSlots] = {};
    uint8_t r[kScreenReportBytes];
    Collection c;
    screenReport(sl, r);
    CHECK(!m.report(r, c));

    sl[2] = ScreenSlot{uint8_t(kSlotTip | kSlotInRange | kSlotValid), 3, 16384, 8192};
    screenReport(sl, r);
    CHECK(m.report(r, c) && c.children.size() == 1);
    CHECK(c.children[0].index == 3 && c.children[0].finger && c.children[0].touch &&
          (c.children[0].mask & kMaskTouch) && (c.children[0].mask & kMaskRange));
    CHECK(std::fabs(c.children[0].x - 0.5) < 0.001 && std::fabs(c.children[0].y - 0.25) < 0.001);

    sl[2].flags = uint8_t(kSlotTip | kSlotInRange | kSlotValid | kSlotUntouch);
    screenReport(sl, r);
    CHECK(m.report(r, c) && c.children.size() == 1 && (c.children[0].mask & kMaskCancel));

    sl[2].flags = uint8_t(kSlotTip | kSlotInRange);
    screenReport(sl, r);
    CHECK(m.report(r, c) && c.children.size() == 1 && !c.children[0].finger);
}

struct Rig {
    NativeRouter r;
    DriverModel m;
    std::vector<std::vector<uint8_t>> reports;
    std::vector<Collection> events;
    std::vector<NativeNote> notes;
    Rig() { nativeReset(r); }
    void take(const NativeOut &o) {
        for (unsigned i = 0; i < o.count; ++i) {
            reports.emplace_back(o.report[i], o.report[i] + kScreenReportBytes);
            Collection c;
            if (m.report(o.report[i], c)) events.push_back(c);
        }
        for (unsigned i = 0; i < o.noteCount; ++i) notes.push_back(o.notes[i]);
    }
    void frame(const std::vector<InjectPoint> &pts) {
        NativeContact c[kScreenSlots + 2];
        const unsigned n = pts.size() < (kScreenSlots + 2) ? unsigned(pts.size()) : (kScreenSlots + 2);
        for (unsigned i = 0; i < n; ++i)
            c[i] = NativeContact{pts[i].id, pts[i].palm, pts[i].px, pts[i].py};
        NativeOut o;
        nativeUpdate(r, c, n, kPanelW, kPanelH, o);
        take(o);
    }
    void lift(unsigned n = 2) { for (unsigned i = 0; i < n; ++i) frame({}); }
    unsigned count(NativeNoteKind k) const { unsigned n = 0; for (const auto &x : notes) n += (x.kind == k); return n; }
    std::vector<std::pair<uint32_t, bool>> transitions() const {
        std::vector<std::pair<uint32_t, bool>> t;
        for (const auto &e : events)
            for (const auto &ch : e.children)
                if (ch.mask & kMaskTouch) t.push_back({ch.index, ch.touch});
        return t;
    }
};

static void testTapAndDrag() {
    Rig rig;
    for (int i = 0; i < 4; ++i) rig.frame({{1, false, 1696, 1200}});
    rig.lift();
    CHECK(rig.r.downs == 1 && rig.r.ups == 1 && rig.r.cancels == 0 && nativeIdle(rig.r));
    const auto t = rig.transitions();
    CHECK(t.size() == 2 && t[0] == std::make_pair(1u, true) && t[1] == std::make_pair(1u, false));
    const Child &first = rig.events.front().children.front();
    CHECK(first.finger && std::fabs(first.x - 1696.0 / (kPanelW - 1)) < 0.002 &&
          std::fabs(first.y - 1200.0 / (kPanelH - 1)) < 0.002);
    const size_t afterLift = rig.reports.size();
    rig.lift(4);
    CHECK(rig.reports.size() == afterLift);

    // Drag monotonically across the panel.
    Rig drag;
    for (int i = 0; i <= 40; ++i) drag.frame({{1, false, 600 + 40 * i, 1000}});
    drag.lift();
    unsigned moves = 0;
    double lastX = -1;
    bool monotonic = true;
    for (const auto &e : drag.events) {
        for (const auto &ch : e.children) {
            if (ch.touch && (ch.mask & kMaskPosition) && !(ch.mask & kMaskTouch)) ++moves;
            if (ch.touch) { monotonic = monotonic && ch.x >= lastX; lastX = ch.x; }
        }
    }
    CHECK(moves == 40 && monotonic && std::fabs(lastX - 2200.0 / (kPanelW - 1)) < 0.002);
    CHECK(drag.transitions().size() == 2 && drag.m.overloads == 0);
}

static void testMultiFingerAndOverflow() {
    // 2F pinch -> lift right finger -> left finger keeps its Contact Identifier.
    Rig rig;
    for (int i = 0; i <= 15; ++i)
        rig.frame({{1, false, 1400 - 15 * i, 1200}, {2, false, 1992 + 15 * i, 1200}});
    CHECK(rig.r.downs == 2 && rig.r.maxFingers == 2);
    for (int i = 0; i < 8; ++i)
        rig.frame({{1, false, 1175 - 15 * i, 1200}});
    rig.lift();
    CHECK(rig.r.ups == 2 && nativeIdle(rig.r) && rig.m.overloads == 0);
    CHECK(rig.transitions().size() == 4);

    // 3F and 4F simultaneous touches (system gestures: Mission Control / Spaces).
    Rig four;
    for (int i = 0; i <= 10; ++i) {
        four.frame({
            {1, false, 1000 + 20 * i, 1200},
            {2, false, 1400 + 20 * i, 1200},
            {3, false, 1800 + 20 * i, 1200},
            {4, false, 2200 + 20 * i, 1200},
        });
    }
    CHECK(four.r.downs == 4 && four.r.maxFingers == 4);
    CHECK(four.events.back().children.size() == 4);
    for (const auto &ch : four.events.back().children) CHECK(ch.touch && ch.finger && ch.index >= 1 && ch.index <= 4);
    four.lift();
    CHECK(four.r.ups == 4 && nativeIdle(four.r) && four.m.overloads == 0);

    // 9th finger overflow and slot reuse on next frame after a lift.
    NativeRouter r;
    nativeReset(r);
    NativeContact c[9];
    for (unsigned i = 0; i < 9; ++i) c[i] = NativeContact{uint8_t(1 + i), false, int32_t(200 + 300 * i), 1000};
    NativeOut o;
    nativeUpdate(r, c, 9, kPanelW, kPanelH, o);
    CHECK(o.count == 1 && r.downs == 8 && r.full == 1);
    nativeUpdate(r, c + 1, 8, kPanelW, kPanelH, o);
    CHECK(o.count == 1 && r.ups == 1 && r.full == 2 && r.downs == 8);
    nativeUpdate(r, c + 1, 8, kPanelW, kPanelH, o);
    CHECK(o.count == 1 && r.downs == 9 && r.slot[0].track == c[8].id);
    nativeUpdate(r, c, 0, kPanelW, kPanelH, o);
    CHECK(o.count == 1 && r.ups == 9);
    nativeUpdate(r, c, 0, kPanelW, kPanelH, o);
    CHECK(o.count == 0 && nativeIdle(r));
}

static void testPalmsAndCancel() {
    // Resting palm beside dragging finger never allocates a slot.
    {
        Rig rig;
        for (int i = 0; i <= 10; ++i) rig.frame({{1, false, 1000 + 20 * i, 1200}, {2, true, 2600, 2000}});
        rig.lift();
        for (const auto &e : rig.events) CHECK(e.children.size() <= 1);
        CHECK(rig.r.downs == 1 && rig.r.cancels == 0 && nativeIdle(rig.r));
    }
    // Active finger turning into a palm cancels every active touch and blocks until all contacts lift.
    {
        Rig rig;
        for (int i = 0; i < 4; ++i) rig.frame({{1, false, 1000, 1200}, {2, false, 1400, 1200}});
        CHECK(rig.r.downs == 2);
        rig.frame({{1, false, 1000, 1200}, {2, true, 1400, 1200}});
        CHECK(rig.r.palms == 1 && rig.r.cancels == 1 && rig.count(NativeNoteKind::cancel) == 2);
        const Collection &cancel = rig.events[rig.events.size() - 2];
        const Collection &release = rig.events.back();
        CHECK(cancel.children.size() == 2 && release.children.size() == 2);
        for (const auto &ch : cancel.children) CHECK((ch.mask & kMaskCancel) != 0);
        for (const auto &ch : release.children) CHECK(!ch.touch && (ch.mask & kMaskTouch));
        const size_t beforeBlocked = rig.reports.size();
        for (int i = 0; i < 4; ++i) rig.frame({{1, false, 1100 + 10 * i, 1200}, {2, true, 1400, 1200}});
        CHECK(rig.reports.size() == beforeBlocked && !nativeIdle(rig.r));
        rig.lift();
        CHECK(nativeIdle(rig.r));
        rig.frame({{3, false, 2000, 600}});
        rig.lift();
        CHECK(rig.r.downs == 3 && rig.m.overloads == 0);
    }
    // A pen comes near: the resting hand's touch is cancelled, and stays out after the pen left until it lifts.
    {
        Rig rig;
        rig.frame({{1, false, 1000, 1200}});
        NativeOut o;
        nativeHold(rig.r, 1, o);
        rig.take(o);
        CHECK(rig.count(NativeNoteKind::cancel) == 1 && !rig.events.back().children[0].touch);
        nativeHold(rig.r, 2, o);
        CHECK(o.count == 0);
        rig.frame({{1, false, 1010, 1200}, {2, false, 1400, 1200}});
        CHECK(rig.r.downs == 1);
        rig.lift();
        rig.frame({{1, false, 1000, 1200}});
        CHECK(rig.r.downs == 2);
        // The hand lifted while the pen was near: the first finger after it counts.
        nativeHold(rig.r, 0, o);
        rig.take(o);
        rig.frame({{1, false, 1000, 1200}});
        CHECK(rig.r.downs == 3);
    }
    // ESD / mode-switch nativeCancel releases active contacts cleanly and is a no-op when idle.
    {
        Rig rig;
        rig.frame({{1, false, 1000, 1000}, {2, false, 1500, 1000}});
        NativeOut o;
        nativeCancel(rig.r, o);
        rig.take(o);
        CHECK(o.count == 2 && rig.r.cancels == 1 && nativeIdle(rig.r));
        for (const auto &ch : rig.events.back().children) CHECK(!ch.touch);
        nativeCancel(rig.r, o);
        CHECK(o.count == 0);
    }
}

static void testPanelCorners() {
    const InjectPoint corners[] = {
        {1, false, 0, 0},
        {1, false, kPanelW - 1, 0},
        {1, false, 0, kPanelH - 1},
        {1, false, kPanelW - 1, kPanelH - 1},
    };
    const double xy[][2] = {{0, 0}, {1, 0}, {0, 1}, {1, 1}};
    for (unsigned corner = 0; corner < 4; ++corner) {
        Rig rig;
        rig.frame({corners[corner]});
        CHECK(!rig.events.empty() && rig.events.front().children.size() == 1);
        if (rig.events.empty() || rig.events.front().children.empty()) continue;
        const Child &ch = rig.events.front().children.front();
        CHECK(ch.touch && ch.x == xy[corner][0] && ch.y == xy[corner][1]);
    }
}

static void testInjectParserAndPlayback() {
    InjectScript sc;
    // Empty or malformed scripts must be rejected with non-zero 1-based error offset.
    CHECK(injectParse("", 0, kPanelW, kPanelH, sc) != 0);
    CHECK(injectParse("100:3392,100", 12, kPanelW, kPanelH, sc) != 0);   // x out of bounds
    CHECK(injectParse("100:100,2400", 12, kPanelW, kPanelH, sc) != 0);   // y out of bounds
    CHECK(injectParse("100:-1,100", 10, kPanelW, kPanelH, sc) != 0);     // negative x
    CHECK(injectParse("10001:100,100", 13, kPanelW, kPanelH, sc) != 0);  // duration > max
    CHECK(injectParse("100:100,100,0", 13, kPanelW, kPanelH, sc) != 0);  // area < 1

    CHECK(injectParse("100:p100,100,16385", 18, kPanelW, kPanelH, sc) != 0);  // pressure beyond the pen's range

    // The pen hovers, then presses, beside a finger.
    const char *pen = "40:p1000,1200 40:p1000,1200,4000;500,600 40:";
    InjectPoint p[kInjectMaxContacts];
    CHECK(injectParse(pen, unsigned(std::strlen(pen)), kPanelW, kPanelH, sc) == 0);
    CHECK(injectAt(sc, 10, p) == 1 && p[0].pen && !p[0].pressure && !p[0].palm);
    CHECK(injectAt(sc, 50, p) == 2 && p[0].pen && p[0].pressure == 4000 && !p[0].palm && !p[1].pen && p[1].px == 500);
    CHECK(injectAt(sc, 100, p) == 0);

    // Two-finger spread (pinch zoom) script with clean lift.
    const char *pinch = "80:1400,1200;1992,1200 400:800,1200;2592,1200 80:";
    CHECK(injectParse(pinch, unsigned(std::strlen(pinch)), kPanelW, kPanelH, sc) == 0);
    CHECK(sc.count == 3 && sc.totalMs == 560);

    Rig rig;
    InjectPoint pts[kInjectMaxContacts];
    for (uint32_t t = 0;; t += 8) {
        if (t > sc.totalMs) t = sc.totalMs;
        const unsigned n = injectAt(sc, t, pts);
        std::vector<InjectPoint> v(pts, pts + n);
        rig.frame(v);
        if (t >= sc.totalMs) break;
    }
    rig.lift(2);
    CHECK(rig.r.downs == 2 && rig.r.ups == 2 && rig.r.cancels == 0 && nativeIdle(rig.r));
    double spread0 = 0, spread1 = 0;
    for (const auto &e : rig.events) {
        if (e.children.size() == 2 && e.children[0].touch && e.children[1].touch) {
            const double s = std::fabs(e.children[0].x - e.children[1].x);
            if (spread0 == 0) spread0 = s;
            spread1 = s;
        }
    }
    // 592 / 3391 (~0.174) -> 1792 / 3391 (~0.528)
    CHECK(spread0 > 0.16 && spread0 < 0.19 && spread1 > 0.51 && spread1 < 0.54);

    // Palm injection via area >= kPalmAreaThreshold.
    const char *palm = "40:1000,1200;1400,1200 40:1000,1200;1400,1200,80 40:";
    CHECK(injectParse(palm, unsigned(std::strlen(palm)), kPanelW, kPanelH, sc) == 0);
    Rig palmRig;
    for (uint32_t t = 0;; t += 8) {
        if (t > sc.totalMs) t = sc.totalMs;
        const unsigned n = injectAt(sc, t, pts);
        palmRig.frame(std::vector<InjectPoint>(pts, pts + n));
        if (t >= sc.totalMs) break;
    }
    palmRig.lift(2);
    CHECK(palmRig.r.downs == 2 && palmRig.r.palms == 1 && palmRig.r.cancels == 1 && nativeIdle(palmRig.r));
}

static void testUuid() {
    CHECK(screenUuidValid("4E474F50-4449-5350-0000-000000008750"));
    CHECK(screenUuidValid("01234567-89AB-CDEF-0123-456789abcdef"));
    CHECK(!screenUuidValid(nullptr) && !screenUuidValid("") && !screenUuidValid("<main>"));
    CHECK(!screenUuidValid("01234567-89AB-CDEF-0123-456789abcde"));
    CHECK(!screenUuidValid("01234567-89AB-CDEF-0123-456789abcdef0"));
    CHECK(!screenUuidValid("0123456789AB-CDEF-0123-456789abcdef-"));
    CHECK(!screenUuidValid("01234567-89AB-CDEF-0123-456789abcdeg"));
}

int main() {
    testUuid();
    testDescriptor();
    testDriverModel();
    testTapAndDrag();
    testMultiFingerAndOverflow();
    testPalmsAndCancel();
    testPanelCorners();
    testInjectParserAndPlayback();
    if (failures) {
        std::printf("touch native host: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("touch native host PASS (descriptor %u bytes, report %u bytes, %u slots, panel %dx%d %u.%ux%u.%u mm)\n",
                kScreenDescriptor.length, kScreenReportBytes, kScreenSlots, kPanelW, kPanelH,
                kScreenPhysW / 10, kScreenPhysW % 10, kScreenPhysH / 10, kScreenPhysH % 10);
    return 0;
}
