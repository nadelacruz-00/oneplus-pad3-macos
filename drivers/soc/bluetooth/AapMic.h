// SPDX-License-Identifier: BSD-2-Clause-Patent
// The microphone of an AirPods headset, over the accessory channel and next to the music.
//
// The channel (AAP) belongs to macOS: a message is 04 00 04 00, a 16-bit opcode and its body, in one L2CAP packet. Opcode 0x58 is
// the microphone: body = a field of 0 (1 from the headset), the length, then a type (0x0100 start, 0x0103 stop, 0x0101 the answer
// with 1 for yes after it) and its values. The audio is AAC-ELD, mono, in 0x58 messages of their own.
//
// This driver adds its own start and stop to what macOS sends. Two rules keep macOS's traffic whole:
//   - an added packet goes out only between two whole L2CAP packets of the host on the link, never between fragments;
//   - the controller's buffers are counted by the host. One is kept back from it (ErhaiBtHciShim: aclReserved), one added packet
//     is under way at a time, and its completion is taken out of what the host is told.
//
// Without music macOS lets the link sleep (sniff mode): it then carries a packet every few hundred milliseconds, far too few for
// the audio. The driver wakes it for as long as a program records.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace sm8750bt {

struct AapMic {
  enum State : uint8_t { Off, Starting, On };
  static constexpr size_t kMaxMessage = 64;            // body after 04 00 04 00
  static constexpr size_t kMaxPacket = 13 + kMaxMessage;
  static constexpr uint64_t kAnswerUs = 2000000, kRetryUs = 2000000, kSilentUs = 3000000;
  // A start 73 ms after a stop was confirmed, but only one message of audio followed. One 1.7 s after a stop has worked; if
  // kRestUs is too short, the silence of a new recording shows it after kFalseStartUs, and the next try waits for kRetryUs.
  static constexpr uint64_t kRestUs = 1000000, kFalseStartUs = 1000000;
  static constexpr uint64_t kNewMessages = 33;   // a second of audio

  // The channel, known once both sides have sent a message on it (macOS opens it without an L2CAP connection request).
  bool onLink = false;
  uint16_t handle = 0, remoteCid = 0, localCid = 0;
  size_t hostRest = 0;      // what is missing of the host's L2CAP packet on the link

  State state = Off;
  bool accepted = false;    // the last answer
  uint64_t sinceUs = 0, retryAtUs = 0;
  uint32_t starts = 0, stops = 0, refused = 0, unanswered = 0, stalled = 0, extras = 0;
  uint64_t messages = 0, lastMessageUs = 0, longestGapUs = 0;
  uint32_t lastAnswer = 0;  // type << 8 | the byte after it

  uint8_t mode = 0;         // of the link: 0 active, 2 sniff
  uint16_t interval = 0;    // of sniff mode, in 0.625 ms
  uint64_t wokenUs = 0;
  uint32_t wakes = 0;
  static constexpr uint16_t kExitSniff = 0x0804;
  static constexpr uint64_t kWakeUs = 500000, kAsleepUs = 1000000;
  uint64_t asleepUs = 0;    // since when a start waits for the link to wake; 0: none does

  uint8_t extra[kMaxMessage] = {};   // a message to try, 0x58 only
  size_t extraBytes = 0;

  bool ready() const { return onLink && localCid != 0; }

  static uint16_t le16(const uint8_t *p) { return uint16_t(p[0] | p[1] << 8); }

  // An AAP message at the start of an L2CAP packet (p at its length), on channel `known` or on any when that is 0.
  static bool isMessage(const uint8_t *p, size_t n, uint16_t known)
  {
    if (n < 10u || le16(p + 2) < 0x40u || p[4] != 4u || p[5] != 0u || p[6] != 4u || p[7] != 0u || p[9] != 0u) return false;
    if (known && le16(p + 2) == known) return true;
    // An SDP attribute request of transaction 4 starts the same way, but its fifth byte is what is left of the packet.
    return size_t(p[8]) + 5u != le16(p);
  }

  // A packet of the host on its way out, with its H4 type.
  void sending(const uint8_t *b, size_t n)
  {
    if (n < 5u || b[0] != 0x02u) return;
    const uint16_t link = uint16_t(b[1] | (b[2] & 0x0fu) << 8);
    const bool first = (b[2] & 0x30u) != 0x10u;
    if (first && isMessage(b + 5, n - 5u, link == handle ? remoteCid : uint16_t(0)) && (!onLink || (link == handle && le16(b + 7) != remoteCid))) {
      const bool sameLink = onLink;
      close();
      onLink = true;
      handle = link;
      remoteCid = le16(b + 7);
      if (!sameLink) longestGapUs = 0;
    }
    if (!onLink || link != handle) return;
    const size_t have = n - 5u;
    const size_t whole = first ? (have >= 4u ? size_t(le16(b + 5)) + 4u : have) : hostRest;
    hostRest = whole > have ? whole - have : 0u;
  }

  // The next message of this driver as an H4 packet, or 0. `want`: a program is recording. Call between two packets of the host.
  size_t next(uint8_t *out, bool want, bool bufferFree, uint64_t nowUs)
  {
    static const uint8_t start[15] = {0x58, 0, 0, 0, 9, 0, 0x00, 0x01, 0x82, 0, 0, 0, 0x04, 0x96, 0};
    static const uint8_t stop[8] = {0x58, 0, 0, 0, 2, 0, 0x03, 0x01};
    if (!ready() || !bufferFree || hostRest) return 0;
    if (extraBytes) {
      const size_t n = packet(out, extra, extraBytes);
      extraBytes = 0;
      ++extras;
      return n;
    }
    if (state == Off) {
      if (!want) asleepUs = 0;
      if (!want || nowUs < retryAtUs) return 0;
      // A start on a sleeping link may stay without an answer: wake() comes first, but is not waited for without end.
      if (mode == 2u) {
        if (!asleepUs) asleepUs = nowUs;
        if (nowUs - asleepUs < kAsleepUs) return 0;
      }
      asleepUs = 0;
      state = Starting;
      accepted = false;
      sinceUs = nowUs;
      messages = longestGapUs = lastMessageUs = 0;
      ++starts;
      return packet(out, start, sizeof start);
    }
    if (want) {
      const uint64_t silent = messages < kNewMessages ? kFalseStartUs : kSilentUs;
      if (state == Starting && nowUs - sinceUs >= kAnswerUs) ++unanswered;
      else if (state == On && nowUs - lastMessageUs >= silent) ++stalled;
      else return 0;
    }
    retryAtUs = nowUs + (want ? kRetryUs : kRestUs);
    state = Off;
    ++stops;
    return packet(out, stop, sizeof stop);
  }

  // Exit Sniff Mode for the link as an H4 packet of 6 bytes, or 0: when a recording needs it, at most every kWakeUs.
  size_t wake(uint8_t *out, bool want, uint64_t nowUs)
  {
    if (!ready() || mode != 2u || !(want || state != Off) || (wakes && nowUs - wokenUs < kWakeUs)) return 0;
    const uint8_t command[6] = {0x01, uint8_t(kExitSniff), uint8_t(kExitSniff >> 8), 2, uint8_t(handle), uint8_t(handle >> 8)};
    for (size_t i = 0; i < sizeof command; ++i) out[i] = command[i];
    wokenUs = nowUs;
    ++wakes;
    return sizeof command;
  }

  // An ACL packet of the controller, from its handle on. Returns the bytes of audio message at p + 8, or 0.
  size_t received(const uint8_t *p, size_t n, uint64_t nowUs)
  {
    if (!onLink || n < 14u || uint16_t(p[0] | (p[1] & 0x0fu) << 8) != handle || (p[1] & 0x30u) == 0x10u) return 0;
    if (!isMessage(p + 4, n - 4u, localCid)) return 0;
    localCid = le16(p + 6);
    if (le16(p + 12) != 0x58u || size_t(le16(p + 4)) + 8u != n) return 0;
    if (n >= 21u && p[19] == 0x01u && p[18] <= 0x06u) {
      lastAnswer = uint32_t(le16(p + 18)) << 8 | p[20];
      if (p[18] == 0x01u) {
        accepted = p[20] == 1u;
        if (!accepted && state == Starting) {
          state = Off;
          retryAtUs = nowUs + kRetryUs;
          ++refused;
        }
      }
      return 0;
    }
    if (state == Off) return 0;   // what was still under way after the stop
    state = On;
    if (messages && nowUs - lastMessageUs > longestGapUs) longestGapUs = nowUs - lastMessageUs;
    lastMessageUs = nowUs;
    ++messages;
    return n - 8u;
  }

  // A whole event of the controller: the channel is gone with its link, or with a reset.
  void observeEvent(const uint8_t *p, size_t n)
  {
    if (onLink && n >= 8u && p[0] == 0x14u && p[2] == 0u && uint16_t(p[3] | (p[4] & 0x0fu) << 8) == handle) {
      mode = p[5];
      interval = le16(p + 6);
    }
    const bool gone = n >= 6u && p[0] == 0x05u && p[2] == 0u && uint16_t(p[3] | (p[4] & 0x0fu) << 8) == handle;
    const bool reset = n >= 6u && p[0] == 0x0eu && p[3] == 0x03u && p[4] == 0x0cu && p[5] == 0u;
    if (gone || reset) close();
  }

  void close()
  {
    onLink = accepted = false;
    remoteCid = localCid = 0;
    hostRest = extraBytes = 0;
    state = Off;
    retryAtUs = asleepUs = 0;
    mode = 0;
    interval = 0;
  }

 private:
  size_t packet(uint8_t *out, const uint8_t *body, size_t bytes) const
  {
    const size_t l2cap = 4u + bytes, acl = 4u + l2cap;
    const uint8_t head[13] = {0x02, uint8_t(handle), uint8_t(0x20u | handle >> 8), uint8_t(acl), 0, uint8_t(l2cap), 0,
                              uint8_t(remoteCid), uint8_t(remoteCid >> 8), 4, 0, 4, 0};
    for (size_t i = 0; i < sizeof head; ++i) out[i] = head[i];
    for (size_t i = 0; i < bytes; ++i) out[sizeof head + i] = body[i];
    return sizeof head + bytes;
  }
};

// Messages from the driver's thread to the program that records, each after its length (16 bits). The oldest go first when it is
// full. The caller locks.
struct AapMicQueue {
  static constexpr size_t kBytes = 32768;   // nearly 3 s
  uint8_t data[kBytes] = {};
  size_t head = 0, used = 0;
  uint64_t dropped = 0;

  void clear() { head = used = 0; }

  void put(const uint8_t *message, size_t n)
  {
    if (n == 0u || n > 0xffffu || n + 2u > kBytes) return;
    while (used + n + 2u > kBytes) {
      skip(size_t(at(0) | at(1) << 8) + 2u);
      ++dropped;
    }
    push(uint8_t(n));
    push(uint8_t(n >> 8));
    for (size_t i = 0; i < n; ++i) push(message[i]);
  }

  // As many whole messages as fit.
  size_t take(uint8_t *out, size_t room)
  {
    size_t done = 0;
    while (used) {
      const size_t n = size_t(at(0) | at(1) << 8) + 2u;
      if (n > room - done) break;
      for (size_t i = 0; i < n; ++i) out[done + i] = at(i);
      skip(n);
      done += n;
    }
    return done;
  }

 private:
  uint8_t at(size_t i) const { return data[(head + i) % kBytes]; }
  void skip(size_t n) { head = (head + n) % kBytes; used -= n; }
  void push(uint8_t b) { data[(head + used++) % kBytes] = b; }
};

}  // namespace sm8750bt
