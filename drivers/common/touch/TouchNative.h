// SPDX-License-Identifier: BSD-2-Clause-Patent
// Copyright (c) 2026, Leo Zhang. All rights reserved.
// Origin: lenzhang/UniXNU-xiaomipad8pro@ba3f4c833e93e47a319d8a6668f6b2baf06d4311 (package/PianoTouch/TouchNative.h)
//
// Native direct-touch slot router: maps tracked contacts onto the eight HID Finger collections of
// TouchScreenHid.h (Contact Identifier = slot + 1), handles clean lifts, palm cancellation (Tip + Untouch
// followed by release, blocked until every contact lifts), and recovery cancellation in the panel's own
// axes (rotated by BackBoard via displayUUID).
#ifndef SM8750_TOUCH_NATIVE_H
#define SM8750_TOUCH_NATIVE_H
#include <stdint.h>
#include "TouchScreenHid.h"

namespace sm8750touch {

struct NativeContact {
  uint8_t id;
  bool palm;
  int32_t x, y;        // in the panel's own axes, on the scale nativeUpdate() is given
};

enum class NativeSlotState : uint8_t { free, touching, lifting };
struct NativeSlotRec {
  NativeSlotState state = NativeSlotState::free;
  uint8_t track = 0;
  uint16_t x = 0, y = 0;
};

enum class NativeNoteKind : uint8_t { down, up, cancel, palm, full };
struct NativeNote {
  NativeNoteKind kind;
  uint8_t slot, track;
  uint16_t x, y;
};

struct NativeRouter {
  NativeSlotRec slot[kScreenSlots];
  bool blocked = false;        // after a palm or a pen: nothing until every contact is up
  uint32_t reports = 0, downs = 0, ups = 0, cancels = 0, palms = 0, full = 0, maxFingers = 0;
};

constexpr unsigned kNativeMaxReports = 2, kNativeMaxNotes = 3 * kScreenSlots;
struct NativeOut {
  unsigned count = 0;
  uint8_t report[kNativeMaxReports][kScreenReportBytes];
  unsigned noteCount = 0;
  NativeNote notes[kNativeMaxNotes];
};

inline void nativeReset(NativeRouter &r)
{
  r = NativeRouter{};
}

inline bool nativeIdle(const NativeRouter &r)
{
  if (r.blocked) return false;
  for (const NativeSlotRec &s : r.slot)
    if (s.state == NativeSlotState::touching) return false;
  return true;
}

namespace detail {
inline void nativeNote(NativeOut &o, NativeNoteKind k, unsigned slot, const NativeSlotRec &s)
{
  if (o.noteCount < kNativeMaxNotes) o.notes[o.noteCount++] = NativeNote{k, uint8_t(slot), s.track, s.x, s.y};
}
inline void nativeEmit(NativeRouter &r, NativeOut &o, const ScreenSlot slots[kScreenSlots])
{
  if (o.count >= kNativeMaxReports) return;
  screenReport(slots, o.report[o.count++]);
  ++r.reports;
}
// Cancel every active touch with Tip + Untouch, then release them.
inline void nativeCancelAll(NativeRouter &r, NativeOut &o)
{
  ScreenSlot a[kScreenSlots] = {}, b[kScreenSlots] = {};
  bool any = false;
  for (unsigned s = 0; s < kScreenSlots; ++s) {
    NativeSlotRec &k = r.slot[s];
    if (k.state != NativeSlotState::touching) continue;
    any = true;
    a[s] = ScreenSlot{uint8_t(kSlotTip | kSlotInRange | kSlotValid | kSlotUntouch), uint8_t(s + 1), k.x, k.y};
    b[s] = ScreenSlot{uint8_t(kSlotValid), uint8_t(s + 1), k.x, k.y};
    nativeNote(o, NativeNoteKind::cancel, s, k);
  }
  for (NativeSlotRec &k : r.slot) k = NativeSlotRec{};
  if (!any) return;
  ++r.cancels;
  nativeEmit(r, o, a);
  nativeEmit(r, o, b);
}
}  // namespace detail

inline void nativeCancel(NativeRouter &r, NativeOut &o)
{
  o = NativeOut{};
  detail::nativeCancelAll(r, o);
  r.blocked = false;
}

// A pen is near and its hand rests on the glass: touches end as cancelled, and the n contacts down count again only after all lift.
inline void nativeHold(NativeRouter &r, unsigned n, NativeOut &o)
{
  o = NativeOut{};
  detail::nativeCancelAll(r, o);
  r.blocked = n > 0;
}

inline void nativeUpdate(NativeRouter &r, const NativeContact *c, unsigned n, int32_t panelW, int32_t panelH,
                         NativeOut &o)
{
  o = NativeOut{};
  // Slots a lift emptied on the previous frame are free from this frame on.
  for (NativeSlotRec &k : r.slot)
    if (k.state == NativeSlotState::lifting) k = NativeSlotRec{};
  if (r.blocked) {
    if (n == 0) r.blocked = false;
    return;
  }
  // A followed finger that turned palm cancels every active touch until all contacts lift.
  for (unsigned i = 0; i < n; ++i) {
    if (!c[i].palm) continue;
    for (const NativeSlotRec &k : r.slot)
      if (k.state == NativeSlotState::touching && k.track == c[i].id) {
        ++r.palms;
        NativeSlotRec tmp = k;
        detail::nativeNote(o, NativeNoteKind::palm, unsigned(&k - r.slot), tmp);
        detail::nativeCancelAll(r, o);
        r.blocked = n > 0;
        return;
      }
  }
  auto pos = [&](const NativeContact &k, uint16_t &x, uint16_t &y) {
    x = screenScale(k.x, panelW);
    y = screenScale(k.y, panelH);
  };
  ScreenSlot out[kScreenSlots] = {};
  bool send = false;
  for (unsigned s = 0; s < kScreenSlots; ++s) {
    NativeSlotRec &k = r.slot[s];
    if (k.state != NativeSlotState::touching) continue;
    const NativeContact *found = nullptr;
    for (unsigned i = 0; i < n && !found; ++i)
      if (!c[i].palm && c[i].id == k.track) found = &c[i];
    send = true;
    if (found) {
      pos(*found, k.x, k.y);
      out[s] = ScreenSlot{uint8_t(kSlotTip | kSlotInRange | kSlotValid), uint8_t(s + 1), k.x, k.y};
    } else {
      out[s] = ScreenSlot{uint8_t(kSlotValid), uint8_t(s + 1), k.x, k.y};
      k.state = NativeSlotState::lifting;
      ++r.ups;
      detail::nativeNote(o, NativeNoteKind::up, s, k);
    }
  }
  for (unsigned i = 0; i < n; ++i) {
    if (c[i].palm) continue;
    bool known = false;
    for (const NativeSlotRec &k : r.slot) known = known || (k.state != NativeSlotState::free && k.track == c[i].id);
    if (known) continue;
    unsigned s = 0;
    while (s < kScreenSlots && r.slot[s].state != NativeSlotState::free) ++s;
    if (s == kScreenSlots) {
      ++r.full;
      if (o.noteCount < kNativeMaxNotes) o.notes[o.noteCount++] = NativeNote{NativeNoteKind::full, 0xff, c[i].id, 0, 0};
      continue;
    }
    NativeSlotRec &k = r.slot[s];
    k.state = NativeSlotState::touching;
    k.track = c[i].id;
    pos(c[i], k.x, k.y);
    out[s] = ScreenSlot{uint8_t(kSlotTip | kSlotInRange | kSlotValid), uint8_t(s + 1), k.x, k.y};
    send = true;
    ++r.downs;
    detail::nativeNote(o, NativeNoteKind::down, s, k);
  }
  unsigned touching = 0;
  for (const NativeSlotRec &k : r.slot) touching += k.state == NativeSlotState::touching;
  if (touching > r.maxFingers) r.maxFingers = touching;
  if (send) detail::nativeEmit(r, o, out);
}

}  // namespace sm8750touch
#endif
