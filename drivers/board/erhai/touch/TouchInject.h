// SPDX-License-Identifier: BSD-2-Clause-Patent
// Copyright (c) 2026, Leo Zhang. All rights reserved.
// Origin: lenzhang/UniXNU-xiaomipad8pro@ba3f4c833e93e47a319d8a6668f6b2baf06d4311 (package/PianoTouch/TouchInject.h)
// Adapted for OnePlus Pad 2 Pro (erhai): direct landscape panel contacts (no raw capacitive matrix stage).
//
// Development-only keyframe touch injection (gated by boot argument erhai-touch-inject=1, never enabled in
// production builds). Segments are whitespace-separated "MS:x,y[,area];x,y ..." in landscape panel pixels
// (0..panelW-1, 0..panelH-1). Area >= 48 flags a palm. Consecutive segments with the same contact count
// linearly interpolate over MS milliseconds; "MS:" alone holds zero contacts (a lift). "px,y[,pressure]" is the pen: it hovers
// without a pressure, and a segment without it stops its frames with no report that it left.
#ifndef ERHAI_TOUCH_INJECT_H
#define ERHAI_TOUCH_INJECT_H
#include <stdint.h>

namespace erhaitouch {

constexpr unsigned kInjectMaxSegments = 64;
constexpr unsigned kInjectMaxContacts = 8;
constexpr unsigned kInjectMaxText = 2048;
constexpr uint32_t kInjectMaxMs = 10000;
constexpr uint16_t kFingerNodes = 9;
constexpr uint16_t kPalmAreaThreshold = 48;

struct InjectContact {
  int32_t x, y;
  uint16_t area;       // the pen's pressure
  bool pen;
};

struct InjectSegment {
  uint32_t ms;
  uint8_t n;
  InjectContact c[kInjectMaxContacts];
};

struct InjectScript {
  InjectSegment s[kInjectMaxSegments];
  unsigned count = 0;
  uint32_t totalMs = 0;
};

struct InjectPoint {
  uint8_t id;
  bool palm;
  int32_t px, py;
  bool pen = false;
  uint16_t pressure = 0;
};

// Parse script text (len bytes). Returns 0 on success, or the 1-based character offset of the first error.
inline unsigned injectParse(const char *text, unsigned len, int32_t panelW, int32_t panelH, InjectScript &out)
{
  out.count = 0;
  out.totalMs = 0;
  unsigned i = 0;
  auto at = [&](unsigned k) -> char { return k < len ? text[k] : 0; };
  auto number = [&](int32_t &v) -> bool {
    bool neg = false, any = false;
    int64_t n = 0;
    if (at(i) == '-') { neg = true; ++i; }
    while (at(i) >= '0' && at(i) <= '9') {
      n = n * 10 + (at(i) - '0');
      if (n > 100000) return false;
      ++i;
      any = true;
    }
    v = int32_t(neg ? -n : n);
    return any;
  };
  for (;;) {
    while (at(i) == ' ' || at(i) == '\n' || at(i) == '\r' || at(i) == '\t') ++i;
    if (!at(i)) break;
    if (out.count >= kInjectMaxSegments) return i + 1;
    InjectSegment &s = out.s[out.count];
    s.n = 0;
    int32_t ms;
    if (!number(ms) || ms < 0 || uint32_t(ms) > kInjectMaxMs || at(i) != ':') return i + 1;
    ++i;
    s.ms = uint32_t(ms);
    while (at(i) && at(i) != ' ' && at(i) != '\n' && at(i) != '\r' && at(i) != '\t') {
      if (s.n >= kInjectMaxContacts) return i + 1;
      const bool pen = at(i) == 'p';
      if (pen) ++i;
      int32_t x, y, a = pen ? 0 : kFingerNodes;
      if (!number(x) || at(i) != ',') return i + 1;
      ++i;
      if (!number(y)) return i + 1;
      if (at(i) == ',') {
        ++i;
        if (!number(a) || a < 1 || a > (pen ? 16384 : 2400)) return i + 1;
      }
      if (x < 0 || x >= panelW || y < 0 || y >= panelH) return i + 1;
      s.c[s.n++] = InjectContact{x, y, uint16_t(a), pen};
      if (at(i) == ';') ++i;
      else if (at(i) && at(i) != ' ' && at(i) != '\n' && at(i) != '\r' && at(i) != '\t') return i + 1;
    }
    out.totalMs += s.ms;
    ++out.count;
  }
  return out.count ? 0 : 1;
}

// Sample the script at t ms from its start (0..totalMs). Returns contact count and fills pts[0..n).
inline unsigned injectAt(const InjectScript &sc, uint32_t t, InjectPoint *pts)
{
  uint32_t start = 0;
  for (unsigned k = 0; k < sc.count; ++k) {
    const InjectSegment &s = sc.s[k];
    if (t < start + s.ms || k + 1 == sc.count) {
      const InjectSegment *prev = k ? &sc.s[k - 1] : nullptr;
      const bool move = prev && prev->n == s.n && s.n && s.ms;
      const uint32_t into = t < start ? 0 : t - start > s.ms ? s.ms : t - start;
      for (unsigned j = 0; j < s.n; ++j) {
        int32_t x = s.c[j].x, y = s.c[j].y;
        if (move) {
          x = prev->c[j].x + int32_t((int64_t(s.c[j].x) - prev->c[j].x) * into / s.ms);
          y = prev->c[j].y + int32_t((int64_t(s.c[j].y) - prev->c[j].y) * into / s.ms);
        }
        const InjectContact &c = s.c[j];
        pts[j] = InjectPoint{uint8_t(j + 1), !c.pen && c.area >= kPalmAreaThreshold, x, y, c.pen, uint16_t(c.pen ? c.area : 0)};
      }
      return s.n;
    }
    start += s.ms;
  }
  return 0;
}

}  // namespace erhaitouch
#endif
