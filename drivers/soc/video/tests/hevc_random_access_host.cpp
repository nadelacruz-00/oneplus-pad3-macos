// SPDX-License-Identifier: BSD-2-Clause-Patent
// Origin: https://github.com/lenzhang/UniXNU-xiaomipad8pro commit 3365412ecd7bfe63fd7a7c83e309a25c8bec6119
// Copyright (c) 2026 Leo Zhang.
#include "Sm8750VideoHevcRandomAccess.h"
#include "Sm8750VideoCodec.h"
#include "Sm8750VideoVTContract.h"
#include "VideoStreamState.h"
#include "HEVCFixture.h"
#include <cassert>
#include <cstdio>
#include <initializer_list>

using namespace sm8750video;
using hevcra::Decision;
using hevcra::Phase;

namespace {
// Model the worker's Demt/ACK path with its real credit and completion
// primitives. A drop never takes a native input slot or RAW loan.
struct Session {
  struct Ticket { uint64_t token, serial, epoch; };
  hevcra::State access;
  stream::Ledger frames;
  uint64_t epoch = 1;
  unsigned dma = 0, nullImages = 0, images = 0, terminalErrors = 0;

  explicit Session(bool allowOpenGopStart = false) : access(allowOpenGopStart) {}

  Ticket admit(uint64_t token, hevcra::Picture pic, Decision expected, uint32_t flags = 1) {
    if (frames.stopped || frames.pending == stream::Credits || frames.find(token)) {
      assert(expected == Decision::Reject);
      return {};
    }
    const auto decision = access.admit(pic);
    assert(decision == expected);
    if (decision == Decision::Reject) return {};
    auto *f = frames.accept(token, flags);
    assert(f);
    f->completion.begin(flags, f->serial, 0);
    if (decision == Decision::DecodeNormal) {
      const int in = frames.freeInput();
      assert(in >= 0 && frames.submit(token, unsigned(in)));
      ++dma;
      assert(frames.ebd(unsigned(in)));
    }
    return {token, f->serial, epoch};
  }

  stream::Record *find(Ticket ticket) {
    auto *f = frames.find(ticket.token);
    return f && f->serial == ticket.serial && ticket.epoch == epoch ? f : nullptr;
  }

  bool emit(Ticket ticket) {
    auto *f = find(ticket);
    if (!f || !f->completion.claimEmit()) return false;
    const bool image = f->phase == stream::Phase::Submitted;
    if (image) {
      assert(frames.picture(ticket.token, 0) && frames.release(0, ticket.token));
      ++images;
    } else {
      assert(f->phase == stream::Phase::Queued && frames.inputsEmpty() && frames.loansEmpty());
      ++nullImages;
    }
    assert(vtcontract::completionInfo(f->flags, image, 0) == ((f->flags & 1) | (image ? 0u : 2u)));
    f->completion.sent(true);
    f->phase = stream::Phase::Emitted;
    return true;
  }

  bool acknowledge(Ticket ticket) {
    auto *f = find(ticket);
    if (!f || !f->completion.ack()) return false;
    if (f->completion.synchronous) assert(f->completion.claimReply(true, 1) == ticket.serial);
    return frames.retire(ticket.token);
  }

  void complete(Ticket ticket) {
    assert(emit(ticket) && !emit(ticket));
    assert(acknowledge(ticket) && !acknowledge(ticket));
    assert(!emit(ticket));
  }

  void finish() const {
    assert(!frames.pending && frames.inputsEmpty() && frames.loansEmpty());
    assert(!frames.stopped && frames.accepted == frames.retired);
  }

  void cancel() {
    for (auto &frame : frames.frames) {
      if (frame.phase == stream::Phase::Free) continue;
      if (frame.completion.needsErrorEmit()) {
        assert(frame.completion.claimEmit());
        frame.completion.sent(true);
        ++terminalErrors;
      } else if (frame.completion.synchronous && !frame.completion.emitSent) {
        assert(frame.completion.claimReply(false, 1) == frame.serial);
        ++terminalErrors;
        assert(frames.retire(frame.token));
        continue;
      }
      const Ticket ticket{frame.token, frame.serial, epoch};
      assert(acknowledge(ticket));
    }
    frames.stopped = true;
    assert(!frames.pending && frames.inputsEmpty() && frames.loansEmpty());
    assert(frames.accepted == frames.retired);
  }

  void reopen() {
    assert(frames.stopped && !frames.pending);
    frames = stream::Ledger();
    access.reset();
    ++epoch;
  }
};

void defaultPolicy() {
  for (uint32_t idr : {19u, 20u}) {
    Session s;
    assert(s.access.phase() == Phase::WaitingFirstIrap && !s.access.associatedIrap());
    for (uint32_t type : {0u, 1u, 6u, 7u, 8u, 9u, 16u, 17u, 18u, 21u})
      s.admit(1, {type, 0, 0}, Decision::Reject);
    assert(!s.frames.accepted && !s.access.noRaslOutputFlag());
    s.complete(s.admit(1, {idr, 0, 0}, Decision::DecodeNormal));
    s.complete(s.admit(2, {1, 4, 1}, Decision::DecodeNormal));
    s.finish(); // Joining outstanding VT work preserves decoder history.
    s.complete(s.admit(3, {21, 10, 2}, Decision::DecodeNormal));
    s.complete(s.admit(4, {9, 8, 3}, Decision::DecodeNormal));
    s.complete(s.admit(5, {8, 7, 4}, Decision::DecodeNormal));
    s.finish();
    assert(s.dma == 5 && s.images == 5 && !s.nullImages);
  }
}

void openGopSeek() {
  Session s(true);
  // NAL types and AU indices at the two audited x265 seek points. The full
  // GOP between trailing AUs is elided. POCs model the decode/display order.
  const auto first = s.admit(56, {21, 60, 56}, Decision::DecodeNormal);
  assert(s.access.phase() == Phase::InitialIrapLeading && s.access.noRaslOutputFlag());
  assert(s.access.associatedIrap()->poc == 60 && s.access.associatedIrap()->decodeOrder == 56);
  Session::Ticket drops[4];
  for (unsigned i = 0; i < 4; ++i) {
    const uint64_t au = 57 + i;
    drops[i] = s.admit(au, {i ? 8u : 9u, 58 - int(i), au}, Decision::DropNoOutput, i);
  }
  s.admit(60, {8, 55, 60}, Decision::Reject); // In-flight duplicate.
  assert(s.frames.pending == 5 && s.dma == 1 && !s.nullImages);
  const auto trail = s.admit(61, {1, 64, 61}, Decision::DecodeNormal);
  assert(s.access.phase() == Phase::SteadyState && !s.access.noRaslOutputFlag());
  const auto next = s.admit(116, {21, 120, 116}, Decision::DecodeNormal);
  assert(s.access.associatedIrap()->decodeOrder == 116 && !s.access.noRaslOutputFlag());
  const auto rasl = s.admit(117, {9, 118, 117}, Decision::DecodeNormal);
  // Fill the remaining credits (the ledger grew from 8 to 11 with the AV1 lane's
  // 11-picture firmware minimum) with trailing inter frames, then refuse the next.
  Session::Ticket extra[stream::Credits];
  unsigned extras = 0;
  while (s.frames.pending < stream::Credits) {
    const uint64_t au = 118 + extras;
    extra[extras++] = s.admit(au, {8, 116 - int(extras), au}, Decision::DecodeNormal);
  }
  s.admit(200, {8, 100, 200}, Decision::Reject); // One past the credits.
  assert(s.frames.pending == stream::Credits && s.frames.highWater == stream::Credits);
  s.complete(first);
  for (auto t : drops) s.complete(t);
  s.admit(60, {8, 55, 60}, Decision::Reject); // Replay after retirement.
  s.complete(trail);
  s.complete(next);
  s.complete(rasl);
  for (unsigned i = 0; i < extras; ++i) s.complete(extra[i]);
  for (uint64_t au = 118 + extras; au < 118 + extras + 3; ++au)
    s.complete(s.admit(au, {8, 116 - int(au - 118), au}, Decision::DecodeNormal));
  s.complete(s.admit(121 + extras, {1, 124, 121 + extras}, Decision::DecodeNormal));
  s.finish();
  assert(s.frames.retired == 12 + extras && s.nullImages == 4 && s.dma == 8 + extras && s.images == 8 + extras);
}

void brokenLinkAndReopen() {
  for (uint32_t bla : {16u, 17u, 18u}) {
    Session s(true);
    const auto start = s.admit(1, {bla, 10, 1}, Decision::DecodeNormal);
    assert(s.access.noRaslOutputFlag());
    if (bla == 16) s.complete(s.admit(2, {9, 6, 2}, Decision::DropNoOutput));
    else s.admit(2, {9, 6, 2}, Decision::Reject);
    if (bla != 18) {
      // Decode after BLA, present the RADL pictures before it.
      s.complete(s.admit(3, {7, 8, 3}, Decision::DecodeNormal));
      s.complete(s.admit(4, {6, 7, 4}, Decision::DecodeNormal));
    } else {
      s.admit(3, {7, 8, 3}, Decision::Reject);
      s.admit(4, {6, 7, 4}, Decision::Reject);
    }
    s.complete(start);
    s.finish();
    assert(s.access.phase() == Phase::InitialIrapLeading);
    const auto idr = s.admit(1, {19, 0, 5}, Decision::DecodeNormal); // Recycled wire token.
    assert(s.access.phase() == Phase::SteadyState && s.access.associatedIrap()->nalType == 19);
    assert(!s.emit(start) && !s.acknowledge(start));
    s.admit(6, {8, -2, 6}, Decision::Reject);
    s.complete(s.admit(7, {6, -1, 7}, Decision::DecodeNormal));
    s.complete(idr);
    s.complete(s.admit(8, {20, 0, 8}, Decision::DecodeNormal));
    s.admit(9, {7, -1, 9}, Decision::Reject);
    s.finish();

    s.cancel();
    s.reopen();
    assert(s.access.phase() == Phase::WaitingFirstIrap && !s.access.noRaslOutputFlag());
    assert(!s.access.associatedIrap());
    s.admit(9, {1, 10, 9}, Decision::Reject);
    auto cra = s.admit(1, {21, 30, 1}, Decision::DecodeNormal);
    assert(!s.emit(start) && !s.acknowledge(start));
    assert(s.access.noRaslOutputFlag());
    s.complete(cra);
    s.complete(s.admit(2, {8, 28, 2}, Decision::DropNoOutput));
    s.finish();
  }
}

void cancellation() {
  Session s(true);
  s.complete(s.admit(1, {21, 10, 1}, Decision::DecodeNormal));
  s.complete(s.admit(2, {9, 8, 2}, Decision::DropNoOutput));
  const auto emitted = s.admit(3, {8, 7, 3}, Decision::DropNoOutput);
  assert(s.emit(emitted)); // Cancel while this null-image Demt awaits ACK.
  const auto queued = s.admit(4, {8, 6, 4}, Decision::DropNoOutput);
  s.admit(5, {8, 5, 5}, Decision::DropNoOutput, 0);
  s.cancel();
  assert(!s.emit(emitted) && !s.acknowledge(emitted) && !s.emit(queued));
  assert(s.frames.retired == 5 && s.dma == 1 && s.images == 1 && s.nullImages == 2 && s.terminalErrors == 2);
}

void malformedAndLatePictures() {
  constexpr Decision Reject = Decision::Reject;
  constexpr Decision DecodeNormal = Decision::DecodeNormal;
  constexpr Decision DropNoOutput = Decision::DropNoOutput;
  hevcra::State access(true);
  for (uint32_t type = 0; type < 16; ++type)
    assert(access.admit({type, 0, 0}) == Reject);
  assert(access.admit({21, 120, 0}) == DecodeNormal);
  for (uint32_t type : {10u, 15u, 22u, 23u, 31u, 32u, 63u, 64u, UINT32_MAX})
    assert(access.admit({type, 118, 1}) == Reject);
  assert(access.admit({8, 121, 1}) == Reject);
  assert(access.admit({8, 120, 1}) == Reject);
  assert(access.admit({9, 118, 1}) == DropNoOutput);
  assert(access.admit({1, 124, 1}) == Reject);
  assert(access.admit({3, 124, 2}) == DecodeNormal); // TSA_R, first trailing.
  assert(access.admit({8, 117, 3}) == Reject);
  assert(access.admit({16, 130, 3}) == DecodeNormal && access.noRaslOutputFlag());
  assert(access.admit({9, 129, 4}) == DropNoOutput); // BLA starts a new CVS.

  access.reset();
  assert(access.admit({21, 250, 1}) == DecodeNormal && access.noRaslOutputFlag());
  assert(access.admit({7, 249, 2}) == DecodeNormal && access.noRaslOutputFlag());
  assert(access.admit({21, 258, 3}) == DecodeNormal && !access.noRaslOutputFlag());
  assert(access.admit({8, 257, 4}) == DecodeNormal); // Full POC through LSB wrap.
}

hevcfixture::Bytes sliceAu(const hevcfixture::Fixture &f, unsigned type, unsigned kind, uint32_t pocLsb, unsigned temporal = 0) {
  hevcfixture::Writer w;
  w.put(1, 1);
  if (type >= 16) w.put(0, 1);
  w.ue(0);
  w.ue(kind);
  if (type != 19 && type != 20) { w.put(pocLsb, 8); w.put(1, 1); }
  if (kind != 2) { w.put(0, 1); if (kind == 0) w.put(0, 1); w.ue(0); }
  w.se(0);
  if (f.wpp) w.ue(0);
  w.end();
  w.put(0x80, 8);
  hevcfixture::Bytes au;
  hevcfixture::append(au, w.nal(type, temporal));
  return au;
}

void bitstreamPocAndWrapIntegration() {
  hevcfixture::Fixture f;
  codec::Config cfg;
  assert(codec::parseHevc(f.hvcc.data(), f.hvcc.size(), cfg));

  hevcra::State access(true);
  hevc::PocTracker tracker;
  uint64_t decodeOrder = 0;
  auto feed = [&](unsigned type, unsigned kind, uint32_t pocLsb, unsigned temporal, Decision expected, int32_t expectedPoc) {
    const auto au = sliceAu(f, type, kind, pocLsb, temporal);
    codec::Picture pic;
    assert(codec::accessUnit(au.data(), uint32_t(au.size()), cfg, &pic));
    assert(pic.hasPoc && pic.nalType == type);
    const bool irap = type >= 16 && type <= 21;
    const bool firstIrap = access.phase() == Phase::WaitingFirstIrap;
    const bool resetMsb = irap && (firstIrap || type != 21);
    auto nextAccess = access;
    auto nextTracker = tracker;
    const int32_t poc = nextTracker.compute(pic.pocLsb, cfg.s.pocBits, resetMsb);
    const Decision decision = nextAccess.admit({type, poc, decodeOrder + 1});
    assert(decision == expected);
    if (decision != Decision::Reject) {
      assert(poc == expectedPoc);
      assert(access.admit({type, poc, decodeOrder + 1}) == decision);
      nextTracker.commit(type, pic.temporalId, pic.pocLsb, poc);
      tracker = nextTracker;
      ++decodeOrder;
    }
  };

  // Non-IRAP before first IRAP is rejected without mutating tracker or access state.
  feed(1, 1, 10, 0, Decision::Reject, 0);
  // Open-GOP start at CRA with pocLsb=2; wrapped RASL (pocLsb=254 -> poc=-2) must drop without HFI submit.
  feed(21, 2, 2, 0, Decision::DecodeNormal, 2);
  feed(9, 0, 254, 0, Decision::DropNoOutput, -2);
  feed(8, 0, 255, 1, Decision::DropNoOutput, -1);
  // RADL after initial CRA decodes normally; Tid0Pic stays anchored at CRA (poc=2).
  feed(7, 0, 1, 0, Decision::DecodeNormal, 1);
  // Forward wrap past 256 in steady state: SLNR (type 0/2) and RASL (type 9) must not clobber Tid0Pic.
  feed(1, 1, 100, 0, Decision::DecodeNormal, 100);
  feed(1, 1, 200, 0, Decision::DecodeNormal, 200);
  feed(1, 1, 250, 0, Decision::DecodeNormal, 250);
  feed(0, 0, 252, 0, Decision::DecodeNormal, 252);
  feed(21, 2, 4, 0, Decision::DecodeNormal, 260);
  feed(9, 0, 255, 0, Decision::DecodeNormal, 255);
  feed(1, 1, 6, 0, Decision::DecodeNormal, 262);
}
}

int main() {
  defaultPolicy();
  openGopSeek();
  brokenLinkAndReopen();
  cancellation();
  malformedAndLatePictures();
  bitstreamPocAndWrapIntegration();
  std::puts("Sm8750Video HEVC random access: IDR default, CRA/BLA, RASL/RADL, exactly-once VT credits pass");
}
