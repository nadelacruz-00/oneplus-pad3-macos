// SPDX-License-Identifier: BSD-2-Clause-Patent
// The AirPods microphone's messages (AapMic.h) and the buffer kept back for them (ErhaiBtHciShim.h).
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <vector>
#include "AapMic.h"
#include "ErhaiBtHciShim.h"

using namespace sm8750bt;
using Bytes = std::vector<uint8_t>;

#define CHECK(x) do { if (!(x)) { std::printf("%s:%d: %s\n", __FILE__, __LINE__, #x); std::exit(1); } } while (0)

static constexpr uint16_t kLink = 0x00b, kHostCid = 0x0044, kPeerCid = 0x0b41;

// ACL, from the H4 type on. `whole`: the L2CAP length when this is a first fragment of more.
static Bytes acl(uint16_t link, uint16_t cid, Bytes payload, size_t whole = 0)
{
  const size_t l = whole ? whole : payload.size(), a = payload.size() + 4;
  Bytes b = {2, uint8_t(link), uint8_t(0x20 | link >> 8), uint8_t(a), uint8_t(a >> 8), uint8_t(l), uint8_t(l >> 8), uint8_t(cid), uint8_t(cid >> 8)};
  b.insert(b.end(), payload.begin(), payload.end());
  return b;
}
static Bytes more(uint16_t link, size_t n)
{
  Bytes b = {2, uint8_t(link), uint8_t(0x10 | link >> 8), uint8_t(n), uint8_t(n >> 8)};
  b.resize(5 + n, 0xaa);
  return b;
}
static Bytes aap(std::initializer_list<int> body)
{
  Bytes b = {4, 0, 4, 0};
  for (int v : body) b.push_back(uint8_t(v));
  return b;
}
static size_t in(AapMic &m, const Bytes &b, uint64_t t) { return m.received(b.data() + 1, b.size() - 1, t); }
static void out(AapMic &m, const Bytes &b) { m.sending(b.data(), b.size()); }
static Bytes send(AapMic &m, bool want, uint64_t t, bool room = true)
{
  uint8_t p[AapMic::kMaxPacket];
  const size_t n = m.next(p, want, room, t);
  return Bytes(p, p + n);
}
static const Bytes kNoise = acl(kLink, kPeerCid, aap({9, 0, 0x0d, 2, 0, 0, 0}));
static const Bytes kBattery = acl(kLink, kHostCid, aap({4, 0, 3, 2, 1, 0x64, 2, 1}));
static const Bytes kYes = acl(kLink, kHostCid, aap({0x58, 0, 1, 0, 3, 0, 1, 1, 1}));
static const Bytes kNo = acl(kLink, kHostCid, aap({0x58, 0, 1, 0, 3, 0, 1, 1, 0}));
static const Bytes kStart = acl(kLink, kPeerCid, aap({0x58, 0, 0, 0, 9, 0, 0, 1, 0x82, 0, 0, 0, 4, 0x96, 0}));
static const Bytes kStop = acl(kLink, kPeerCid, aap({0x58, 0, 0, 0, 2, 0, 3, 1}));
static Bytes audio()
{
  Bytes b = aap({0x58, 0, 1, 0, 0x45, 1, 0x58, 0, 1, 0, 0x3f, 1, 0x18, 0x4b});
  b.resize(335, 0x55);
  return acl(kLink, kHostCid, b);
}
static AapMic open()
{
  AapMic m;
  out(m, kNoise);
  (void)in(m, kBattery, 0);
  CHECK(m.ready() && m.remoteCid == kPeerCid && m.localCid == kHostCid);
  return m;
}

static void channel()
{
  AapMic m;
  CHECK(send(m, true, 1).empty());
  (void)in(m, kBattery, 0);                      // the headset alone does not open it
  CHECK(!m.onLink);
  // SDP attribute request, transaction 4: 04 0004 000f ...
  Bytes sdp = {4, 0, 4, 0, 0x0f};
  sdp.resize(20, 0);
  out(m, acl(kLink, 0x41, sdp));
  CHECK(!m.onLink);
  out(m, acl(kLink, 1, aap({9, 0, 1, 2})));      // a fixed channel
  CHECK(!m.onLink);
  out(m, kNoise);
  CHECK(m.onLink && !m.ready() && send(m, true, 1).empty());
  (void)in(m, kBattery, 0);
  CHECK(m.ready());
  // A second headset does not take over; the link's end closes it, another link's does not.
  out(m, acl(0x00c, 0x50, aap({9, 0, 0x0d, 2, 0, 0, 0})));
  CHECK(m.handle == kLink);
  const uint8_t other[6] = {5, 4, 0, 0x0c, 0, 0x13}, gone[6] = {5, 4, 0, 0x0b, 0, 0x13}, reset[6] = {0x0e, 4, 1, 3, 0x0c, 0};
  m.observeEvent(other, 6);
  CHECK(m.ready());
  m.observeEvent(gone, 6);
  CHECK(!m.ready() && !m.onLink);
  m = open();
  m.observeEvent(reset, 6);
  CHECK(!m.ready());
}

static void startStop()
{
  AapMic m = open();
  CHECK(send(m, false, 1).empty());
  CHECK(send(m, true, 1, false).empty());        // no buffer
  CHECK(send(m, true, 1) == kStart && m.state == AapMic::Starting);
  CHECK(send(m, true, 2).empty());
  CHECK(in(m, kYes, 310000) == 0 && m.accepted);
  CHECK(in(m, audio(), 320000) == 335 && m.state == AapMic::On);
  CHECK(in(m, audio(), 420000) == 335 && m.longestGapUs == 100000);
  out(m, kNoise);                                // the noise-control change is macOS's own
  CHECK(m.state == AapMic::On && send(m, true, 430000).empty());
  CHECK(send(m, false, 430000) == kStop && m.state == AapMic::Off);
  CHECK(in(m, audio(), 440000) == 0 && m.state == AapMic::Off);
  CHECK(send(m, false, 440000).empty());
  CHECK(send(m, true, 430000 + AapMic::kRestUs - 1).empty());   // the headset needs a rest
  CHECK(send(m, true, 430000 + AapMic::kRestUs) == kStart && m.starts == 2 && m.stops == 1 && m.messages == 0);
  // 93 bytes: what an SDP request of this start would have too.
  Bytes even = aap({0x58, 0, 1, 0, 0x53, 0, 0x58, 0, 1, 0, 0x4d, 0, 0x18, 0x4b});
  even.resize(93, 0x55);
  CHECK(in(m, acl(kLink, kHostCid, even), 1451000) == 93);
  // Stopped before the answer.
  CHECK(send(m, false, 1460000) == kStop && in(m, kYes, 1470000) == 0 && m.state == AapMic::Off);
}

static void trouble()
{
  AapMic m = open();
  CHECK(send(m, true, 0) == kStart);
  (void)in(m, kNo, 300000);
  CHECK(m.state == AapMic::Off && m.refused == 1 && send(m, true, 300001).empty());
  CHECK(send(m, true, 300000 + AapMic::kRetryUs) == kStart);
  const uint64_t t = 300000 + AapMic::kRetryUs;
  CHECK(send(m, true, t + AapMic::kAnswerUs - 1).empty());
  CHECK(send(m, true, t + AapMic::kAnswerUs) == kStop && m.unanswered == 1);
  const uint64_t u = t + AapMic::kAnswerUs + AapMic::kRetryUs;
  CHECK(send(m, true, u) == kStart);
  (void)in(m, audio(), u + 1);
  // One message only: soon tried again. A recording that has run for a while gets more time.
  CHECK(send(m, true, u + AapMic::kFalseStartUs).empty() && send(m, true, u + 1 + AapMic::kFalseStartUs) == kStop && m.stalled == 1);
  const uint64_t v = u + 1 + AapMic::kFalseStartUs + AapMic::kRetryUs;
  CHECK(send(m, true, v - 1).empty() && send(m, true, v) == kStart);
  for (uint64_t i = 1; i <= AapMic::kNewMessages; ++i) CHECK(in(m, audio(), v + i) == 335);
  const uint64_t w = v + AapMic::kNewMessages + AapMic::kSilentUs;
  CHECK(send(m, true, w - 1).empty() && send(m, true, w) == kStop && m.stalled == 2);
  // Audio of a wrong length, a fragment, or another link is left alone.
  AapMic n = open();
  (void)send(n, true, 0);
  Bytes cut = audio();
  cut.resize(200);
  CHECK(in(n, cut, 1) == 0 && in(n, more(kLink, 100), 1) == 0);
  Bytes else_ = audio();
  else_[1] = 0x0c;
  CHECK(in(n, else_, 1) == 0 && n.state == AapMic::Starting);
}

static void fragments()
{
  AapMic m = open();
  out(m, acl(kLink, 0x60, Bytes(600, 0x80), 900));   // music, first 600 of 900
  CHECK(m.hostRest == 300 && send(m, true, 1).empty());
  out(m, more(0x00c, 300));                          // another link's
  CHECK(m.hostRest == 300);
  out(m, more(kLink, 200));
  CHECK(m.hostRest == 100 && send(m, true, 1).empty());
  out(m, more(kLink, 100));
  CHECK(m.hostRest == 0 && send(m, true, 1) == kStart);
}

static void extra()
{
  AapMic m = open();
  const uint8_t body[8] = {0x58, 0, 0, 0, 2, 0, 3, 1};
  std::memcpy(m.extra, body, 8);
  m.extraBytes = 8;
  CHECK(send(m, false, 1) == kStop && m.extraBytes == 0 && send(m, false, 1).empty());
}

static void queue()
{
  static AapMicQueue q;
  uint8_t message[335], got[4096];
  for (unsigned i = 0; i < 200; ++i) {
    std::memset(message, int(i), sizeof message);
    q.put(message, sizeof message);
  }
  const size_t kept = AapMicQueue::kBytes / 337;
  CHECK(q.dropped == 200 - kept);
  size_t seen = 0;
  while (const size_t n = q.take(got, sizeof got)) {
    CHECK(n % 337 == 0);
    for (size_t at = 0; at < n; at += 337, ++seen)
      CHECK(got[at] == 0x4f && got[at + 1] == 1 && got[at + 2] == uint8_t(200 - kept + seen) && got[at + 336] == got[at + 2]);
  }
  CHECK(seen == kept);
  q.put(message, sizeof message);
  CHECK(q.take(got, 336) == 0 && q.take(got, 337) == 337);
}

// The controller's bytes to the host in pieces of `piece`, with a host that takes `room` at a time.
static Bytes through(ErhaiBtHciShim &s, const Bytes &b, size_t piece, size_t room)
{
  Bytes host;
  for (size_t at = 0; at < b.size();) {
    const size_t n = b.size() - at < piece ? b.size() - at : piece;
    at += s.forwardRealRx(b.data() + at, n, [&](const uint8_t *p, size_t k) {
      const size_t t = k < room ? k : room;
      host.insert(host.end(), p, p + t);
      return t;
    });
  }
  return host;
}

static void buffers()
{
  const Bytes size = {4, 0x0e, 11, 1, 5, 0x10, 0, 0xfd, 3, 0xff, 8, 0, 8, 0};
  // Two links in one event: 0x00c completed 2, the microphone's link 3.
  const Bytes done = {4, 0x13, 9, 2, 0x0c, 0, 2, 0, 0x0b, 0, 3, 0};
  for (size_t piece : {size_t(1), size_t(3), size_t(64)})
    for (size_t room : {size_t(1), size_t(2), size_t(64)}) {
      ErhaiBtHciShim s;
      s.resetController();
      CHECK(!s.ownPacketFree());
      Bytes want = size;
      want[10] = 7;
      CHECK(through(s, size, piece, room) == want && s.scoMtu == 0xff && s.ownPacketFree());
      CHECK(through(s, done, piece, room) == done);
      s.ownPacketSent(kLink);
      CHECK(!s.ownPacketFree());
      Bytes none = {4, 0x13, 5, 1, 0x0b, 0, 0, 0};
      CHECK(through(s, none, piece, room) == none && !s.ownPacketFree());
      want = done;
      want[10] = 2;
      CHECK(through(s, done, piece, room) == want && s.ownPacketFree() && s.ownDone == 1);
      CHECK(through(s, done, piece, room) == done);
      // The link ends with the packet under way.
      s.ownPacketSent(kLink);
      const Bytes gone = {4, 5, 4, 0, 0x0b, 0, 0x13};
      CHECK(through(s, gone, piece, room) == gone && s.ownPacketFree());
    }
  ErhaiBtHciShim s;
  s.resetController();
  Bytes few = size;
  few[10] = 2;
  CHECK(through(s, few, 64, 64) == few && !s.ownPacketFree());
}

static void sleepingLink()
{
  AapMic m = open();
  uint8_t p[6];
  const uint8_t sniff[8] = {0x14, 6, 0, 0x0b, 0, 2, 0x90, 1}, other[8] = {0x14, 6, 0, 0x0c, 0, 0, 0, 0}, active[8] = {0x14, 6, 0, 0x0b, 0, 0, 0, 0};
  CHECK(m.wake(p, true, 1) == 0);
  m.observeEvent(sniff, 8);
  CHECK(m.mode == 2 && m.interval == 400 && m.wake(p, false, 1) == 0);
  m.observeEvent(other, 8);
  CHECK(m.mode == 2);
  const uint8_t want[6] = {1, 4, 8, 2, 0x0b, 0};
  CHECK(m.wake(p, true, 1000) == 6 && !std::memcmp(p, want, 6));
  CHECK(m.wake(p, true, 1001) == 0 && m.wake(p, true, 1000 + AapMic::kWakeUs) == 6 && m.wakes == 2);
  m.observeEvent(active, 8);
  CHECK(m.wake(p, true, 9000000) == 0);
  // The start waits until the link is awake, but not for ever; a recording given up meanwhile does not count.
  m.observeEvent(sniff, 8);
  CHECK(send(m, true, 10000000).empty() && send(m, false, 10500000).empty() && send(m, true, 20000000).empty());
  m.observeEvent(active, 8);
  CHECK(send(m, true, 20000001) == kStart && send(m, false, 20000002) == kStop);
  m.observeEvent(sniff, 8);
  CHECK(send(m, true, 30000000).empty() && send(m, true, 30000000 + AapMic::kAsleepUs - 1).empty());
  CHECK(send(m, true, 30000000 + AapMic::kAsleepUs) == kStart);
}

static void ownCommand()
{
  const Bytes status = {4, 0x0f, 4, 0, 1, 4, 8}, nop = {4, 0x0f, 4, 0, 1, 0, 0}, else_ = {4, 0x0f, 4, 0, 1, 4, 0x10};
  const uint8_t cc[6] = {0x0e, 4, 1, 3, 0x0c, 0};
  for (size_t piece : {size_t(1), size_t(3), size_t(64)})
    for (size_t room : {size_t(1), size_t(2), size_t(64)}) {
      ErhaiBtHciShim s;
      s.resetController();
      CHECK(s.ownCommandFree() && through(s, status, 64, room) == status);
      s.ownCommandSent(AapMic::kExitSniff);
      CHECK(s.ownCommandWaits() && !s.ownCommandFree());
      CHECK(through(s, else_, 64, room) == else_ && s.ownCommandWaits());
      Bytes host;   // a piece that ends between the two bytes of the opcode waits for the second
      Bytes held;
      for (size_t at = 0; at < status.size(); at += piece) {
        held.insert(held.end(), status.begin() + long(at), status.begin() + long(at + piece < status.size() ? at + piece : status.size()));
        while (!held.empty()) {
          const size_t n = s.forwardRealRx(held.data(), held.size(), [&](const uint8_t *q, size_t k) {
            const size_t t = k < room ? k : room;
            host.insert(host.end(), q, q + t);
            return t;
          });
          if (!n) break;
          held.erase(held.begin(), held.begin() + long(n));
        }
      }
      CHECK(host == nop && !s.ownCommandWaits() && s.ownCommandFree());
      CHECK(through(s, status, 64, room) == status);
    }
  ErhaiBtHciShim s;
  s.resetController();
  s.txBuf[0] = 1; s.txBuf[1] = 1; s.txBuf[2] = 0x10;
  s.consumeForwarded();
  CHECK(!s.ownCommandFree());
  s.observeEvent(cc, 6);
  CHECK(s.ownCommandFree());
  s.txBuf[0] = 1; s.txBuf[1] = 0x35; s.txBuf[2] = 0x0c;
  s.consumeForwarded();
  CHECK(s.ownCommandFree());
}

int main()
{
  sleepingLink();
  ownCommand();
  channel();
  startStop();
  trouble();
  fragments();
  extra();
  queue();
  buffers();
  std::puts("aap_mic: ok");
}
