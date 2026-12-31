// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host test of LogCursor.h, the console's reader of the kernel log ring, against a model of the ring and its writer.
//   overrun: a reader stalled for more than a ring skips to the oldest retained byte, counts the loss, and goes on in order.
//   sessions: the first open replays the retained log, a close remembers what had not reached the host, a
//             reopen resumes there (once), the monitor's `log` and `live on`.
//   gap: the reader slept while the writer went round.
#include "LogCursor.h"
#include <cstdio>
#include <cstring>
#include <vector>

using namespace sm8750usb;
static int failures;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)

// The ring and its writer: the byte of absolute position i is byteAt(i); the unwritten part holds 0xee (the previous boot's decayed
// bytes).
struct Ring {
  uint32_t cap;
  std::vector<uint8_t> data;
  uint64_t total = 0;
  uint32_t start = 0, size = 0;    // the header
  explicit Ring(uint32_t c) : cap(c), data(c, 0xee) {}
  static uint8_t byteAt(uint64_t i) { return uint8_t('a' + (i * 7 + i / 251) % 26); }
  void write(uint32_t len)
  {
    for (uint32_t i = 0; i < len; ++i) data[(total + i) % cap] = byteAt(total + i);
    total += len;
    start = uint32_t(total % cap);
    size = uint32_t(total < cap ? total : cap);
  }
};

// The host side: what the reader sends, in order.
struct Host {
  std::vector<uint8_t> got;
  void pump(LogCursor &c, const Ring &r, uint32_t room = 1u << 30)
  {
    for (uint32_t n = c.readable(); n && room; n = c.readable()) {
      const uint32_t take = n < room ? n : room;
      for (uint32_t i = 0; i < take; ++i) got.push_back(r.data[c.index(c.sent + i)]);
      c.consume(take);
      room -= take;
    }
  }
  // got == the log from absolute position from on, without a gap (expected bytes for each)
  bool inOrderFrom(uint64_t from) const
  {
    for (size_t i = 0; i < got.size(); ++i)
      if (got[i] != Ring::byteAt(from + i)) return false;
    return true;
  }
};

static void testLive()   // the reader keeps up over several laps: everything once, in order, each write readable at once
{
  Ring r(8192);
  LogCursor c;
  Host h;
  uint64_t t = 0;
  c.init(r.cap, r.start, r.size, t);
  c.open();
  for (unsigned i = 0; i < 1000; ++i) {
    r.write(1 + i * 37 % 200);
    c.sync(r.start, r.size, t += 50);
    h.pump(c, r);
    CHECK(h.got.size() == r.total);
  }
  CHECK(c.laps == 0 && c.lost == 0 && h.inOrderFrom(0));
}

static void testOverrun()
{
  const uint32_t cap = 8192;
  Ring r(cap);
  LogCursor c;
  Host h;
  uint64_t t = 0;
  c.init(cap, r.start, r.size, t);
  c.open();
  for (unsigned i = 0; i < 100; ++i) {   // 20 KB while the host reads nothing, synced every write
    r.write(200);
    c.sync(r.start, r.size, t += 2000);
  }
  c.sync(r.start, r.size, t += 2000);
  h.pump(c, r);
  const uint64_t from = r.total - (cap - c.margin());
  CHECK(c.laps == 1 && c.lost == from && h.got.size() == cap - c.margin() && h.inOrderFrom(from));
  r.write(300);   // and on from there
  c.sync(r.start, r.size, t += 2000);
  h.pump(c, r);
  CHECK(h.got.size() == cap - c.margin() + 300 && h.inOrderFrom(from));
}

static void testSessions()
{
  const uint32_t cap = 65536;
  {   // the first open replays what the ring holds, a reopen resumes where the host's stream stopped (once)
    Ring r(cap);
    r.write(5000);
    LogCursor c;
    uint64_t t = 0;
    c.init(cap, r.start, r.size, t);
    CHECK(!c.open());
    Host h;
    c.sync(r.start, r.size, t += 2000);
    h.pump(c, r, 3000);                 // the host took 3000 bytes
    c.close(1000);                      // 1000 of them were still queued or in flight at the close
    r.write(4000);                      // the log goes on while the port is closed
    c.sync(r.start, r.size, t += 2000);
    CHECK(c.open() && c.sent == 2000);
    Host h2;
    h2.pump(c, r);
    CHECK(h2.got.size() == 7000 && h2.inOrderFrom(2000) && c.sessions == 2);   // 2000.., not 0..: no second full replay
    c.close(0);
    CHECK(c.open() && c.readable() == 0);      // nothing new: nothing sent again
  }
  {   // a reopen after more than a ring: the oldest retained byte, the loss counted
    Ring r(cap);
    LogCursor c;
    uint64_t t = 0;
    c.init(cap, r.start, r.size, t);
    c.open();
    c.close(0);
    for (unsigned i = 0; i < 40; ++i) {
      r.write(2000);
      c.sync(r.start, r.size, t += 2000);
    }
    c.sync(r.start, r.size, t += 2000);
    c.open();
    Host h;
    h.pump(c, r);
    CHECK(c.lost > 0 && h.inOrderFrom(r.total - (cap - c.margin())));
  }
  {   // the monitor: `log` replays the retained log, `live on` goes on from now
    Ring r(cap);
    r.write(3000);
    LogCursor c;
    c.init(cap, r.start, r.size, 0);
    c.open();
    c.rewind(false);
    CHECK(c.sent == 3000);
    c.rewind(true);
    CHECK(c.sent == 0);
  }
  {   // the ring already wrapped at init (a long boot before the probe): positions still line up with the ring
    Ring r(cap);
    for (unsigned i = 0; i < 50; ++i) r.write(3000);
    LogCursor c;
    uint64_t t = 0;
    c.init(cap, r.start, r.size, t);
    c.open();
    r.write(100);
    c.sync(r.start, r.size, t += 2000);
    Host h;
    h.pump(c, r);
    // the replay started at the oldest safe byte; the 100 written meanwhile overwrote as many of the oldest (counted lost)
    CHECK(h.got.size() == cap - c.margin() && h.inOrderFrom(r.total - (cap - c.margin())) && c.lost == 100);
  }
}

// The USB thread slept (no host) while the log went on.
static void testGap()
{
  const uint32_t cap = 65536;
  constexpr uint64_t kSleep = 60000000;
  {   // the boot's first open, a minute after the last sync: a move that would read as a step back is the newest log
    Ring r(cap);
    r.write(2000);
    LogCursor c;
    uint64_t t = 0;
    c.init(cap, r.start, r.size, t);
    for (unsigned i = 0; i < 52; ++i) r.write(1000);
    c.sync(r.start, r.size, t += kSleep);
    CHECK(c.written == 54000);
    c.open();
    c.sync(r.start, r.size, t += 1500);
    Host h;
    h.pump(c, r);
    CHECK(h.got.size() == 54000 && h.inOrderFrom(0));
  }
  {   // several laps unseen: the replay is the whole ring, not only the last lap's part
    Ring r(cap);
    r.write(2000);
    LogCursor c;
    uint64_t t = 0;
    c.init(cap, r.start, r.size, t);
    for (unsigned i = 0; i < 200; ++i) r.write(1000);
    c.sync(r.start, r.size, t += kSleep);
    c.open();
    c.sync(r.start, r.size, t += 1500);
    Host h;
    h.pump(c, r);
    CHECK(h.got.size() == cap - c.margin() && h.inOrderFrom(r.total - h.got.size()) && c.lost == 0);
  }
  {   // a session that slept with its host: it resumes with the newest log
    Ring r(cap);
    r.write(cap + 5000);
    LogCursor c;
    uint64_t t = 0;
    c.init(cap, r.start, r.size, t);
    c.open();
    c.rewind(false);
    for (unsigned i = 0; i < 64; ++i) r.write(1000);
    c.sync(r.start, r.size, t += kSleep);
    c.sync(r.start, r.size, t += 1500);
    Host h;
    h.pump(c, r);
    CHECK(h.got.size() == cap - c.margin() && h.inOrderFrom(r.total - h.got.size()) && c.lost == 64000 - h.got.size());
  }
}

static void testSmallRing()
{
  LogCursor c;
  c.init(5934, 0, 0, 0);
  CHECK(c.margin() == 5934 / 8);
  c.sync(5900, 5900, 2000);
  CHECK(c.written == 5900);
  c.sync(66, 5934, 4000);
  CHECK(c.written == 6000);
  LogCursor none;
  none.init(0, 0, 0, 0);
  none.sync(10, 10, 10);
  CHECK(none.readable() == 0);
}

int main()
{
  testLive();
  testOverrun();
  testSessions();
  testGap();
  testSmallRing();
  if (failures) {
    std::printf("log_cursor_host: %d FAILED\n", failures);
    return 1;
  }
  std::printf("log_cursor_host: all passed\n");
  return 0;
}
