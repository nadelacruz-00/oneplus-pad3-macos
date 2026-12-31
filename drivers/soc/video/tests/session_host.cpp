// SPDX-License-Identifier: BSD-2-Clause-Patent
// Origin: https://github.com/lenzhang/UniXNU-xiaomipad8pro commit 3365412ecd7bfe63fd7a7c83e309a25c8bec6119
// Copyright (c) 2026 Leo Zhang.
// Independent scripted firmware peer: asynchronous commands, reordered PSC/FBD packets, ownership and fault injection.
#include <cstdio>
#include <cstdlib>
#include <cstdarg>
#include <cstring>
#include <vector>
#include <string>
#include <memory>
#include <algorithm>
#include "VideoSession.h"
#include "VideoArena.h"
#include "vt/Sm8750VideoVTContract.h"
#include "VideoFixture.h"
#include "ZeroPages.h"
using namespace sm8750video;
using namespace sm8750video::session;
static unsigned failures = 0;
constexpr uint32_t kSessionId = 0x56340001, kTimestamp = 1000000;
#define CHECK(x)                                                                                                                           \
  do {                                                                                                                                     \
    if (!(x)) {                                                                                                                            \
      std::printf("FAIL line %u: %s\n", __LINE__, #x);                                                                                     \
      ++failures;                                                                                                                          \
    }                                                                                                                                      \
  } while (0)
struct TestHw {
  uint64_t clock = 0;
  std::string log;
  void barrier() {}
  // The kernel's stage() (Sm8750Video.cpp): the stage word is stored, and one line is written for a stage that failed. The
  // issue asks that the fixtures count what the kernel writes; a kernel stage() that logged every stage would show here.
  int stageWord = 0;
  void stage(int n, const char *what)
  {
    stageWord = n;
    if (n >= 0) return;
    char b[160];
    std::snprintf(b, sizeof b, "FAILED at stage %d: %s", -n, what);
    log += "Sm8750Video: ";
    log += b;
    log += '\n';
  }
  void sleepMs(unsigned n) { clock += uint64_t(n) * 1000; }
  uint64_t nowUs() { return clock; }
  void note(const char *fmt, ...)
  {
    char b[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    log += "Sm8750Video: ";
    log += b;
    log += '\n';
    if (std::getenv("VIDEO_SESSION_ECHO"))
      std::printf("Sm8750Video: %s\n", b);
  }
};
struct TestOps {
  bool fault = false, watchdog = false;
  uint32_t rd(uint64_t pa) { return pa == kIris + kWrapperIntrStatus ? (watchdog ? 8 : 0) : (fault && (pa & 4095) == vsmmu::kFsr ? 2 : 0); }
};
struct Peer {
  TestHw hw;
  TestOps ops;
  vsmmu::Plan plan;
  hfi::Mem mem;
  hfi::Ids ids;
  uint32_t tx[hfi::kBufferWords] = {}, rx[hfi::kBufferWords] = {};
  struct {
    volatile uint8_t *arena = nullptr;
  } dma;
  hfi::Router router;
  struct {
    uint32_t fsr = 0;
  } rep;
  unsigned watchdogSamples = 0, watchdogSeen = 0, rxEvents = 0;
  unsigned inputCount = 0, dpbs = 0, partial = 0, releaseCount = 0, stops = 0, closes = 0, hostErrors = 0;
  uint32_t activeSid = 0;
  uint64_t expectedToken = kTimestamp;
  std::vector<uint8_t> expectedInput = std::vector<uint8_t>(kAccessUnit, kAccessUnit + sizeof kAccessUnit);
  bool dropPsc = false, badRelease = false, dropClose = false, late = false;
  bool opened = false, input = false, raw = false, resumed = false;
  bool allowExtRaw = false;
  bool hevc = false;
  uint32_t depth = 8, firmwareMinimum = 4, hevcPicture = 1, expectedInputCap = 0;
  unsigned expectedReleases = 5;
  CodecGeometry hg;
  std::vector<std::vector<uint32_t>> properties, subscriptions;
  std::vector<uint32_t> uc;
  ZeroPages arena;
  std::vector<std::vector<uint32_t>> raws, pendingReleases;
  std::vector<uint32_t> traceTypes, comvSizes, comvCounts, headers, packets;
  Peer() : uc(kUcBytes / 4), arena(256u << 20)
  {
    mem.uc = uc.data();
    dma.arena = arena.data();
    hfi::initQueues(mem);
    plan.bank = 3;
    plan.pages = 128;
  }
  static std::vector<uint32_t> packet(uint32_t type, uint32_t flags, uint32_t port, uint32_t payload, const std::vector<uint32_t> &v = {})
  {
    std::vector<uint32_t> p = {uint32_t(32 + 4 * v.size()), type, flags, payload, port, 0xeeee, 0, 0};
    p.insert(p.end(), v.begin(), v.end());
    return p;
  }
  void reply(std::vector<std::vector<uint32_t>> packets, uint32_t sid = 0)
  {
    std::vector<uint32_t> b = {32, sid ? sid : activeSid, 0xdddd, 0, 0, 0, 0, uint32_t(packets.size())};
    for (const auto &p : packets)
      b.insert(b.end(), p.begin(), p.end());
    b[0] = uint32_t(4 * b.size());
    CHECK(hfi::write(mem, hfi::kMsgq, b.data(), b[0], [] {}) == 0);
  }
  void packetTrace(const char *, unsigned, const uint32_t *, unsigned) {}
  void drainDebug() {}
  int send(unsigned bytes, const char *)
  {
    // Exercise the real ring, including wrap. The peer consumes it before responding, like the firmware owner.
    CHECK(hfi::write(mem, hfi::kCmdq, tx, bytes, [] {}) == 0);
    uint32_t data[hfi::kBufferWords], size = 0;
    CHECK(hfi::read(mem, hfi::kCmdq, data, sizeof data, &size, [] {}) == 0);
    CHECK(size == bytes);
    CHECK(data[7] == 1 && data[0] == bytes);
    const uint32_t *p = data + 8;
    const uint32_t type = p[1], flags = p[2], port = p[4], payload = p[3];
    headers.push_back(data[2]);
    packets.push_back(p[5]);
    traceTypes.push_back(type);
    if (type == 0x01000003) {
      CHECK(!data[1] && port == 0 && flags == 3 && payload == 1 && p[8] != 0);
      activeSid = p[8];
      opened = true;
      return 0;
    }
    CHECK(opened && data[1] == activeSid);
    if (type == 0x01000005) {
      CHECK(flags == 3 && payload == 0);
      if (port == 1)
        input = true;
      else
        raw = true;
      return 0;
    }
    if (type == 0x01000008) {
      if (allowExtRaw && p[8] == 0x01000007) return 0;
      CHECK(port == 1 && flags == 3 && payload == 1 && p[8] == 0x0100000c && releaseCount == expectedReleases);
      resumed = true;
      for (const auto &b : pendingReleases)
        reply({packet(0x01000009, 0, 1, 5, b)});
      pendingReleases.clear();
      return 0;
    }
    if (type == 0x03000193)
      comvCounts.push_back(p[8]);
    if (type == 0x01000009) {
      CHECK(payload == 5 && p[0] == 96);
      std::vector<uint32_t> b(p + 8, p + 24);
      const uint32_t bt = b[0];
      CHECK((b[10] & 0x200) != 0 && b[3] == 0 && b[4] == 0 && b[6] == 0);
      const bool extOk = allowExtRaw && bt == 2 && b[2] >= vsmmu::kZeroCopyBase && uint64_t(b[2]) + b[5] <= vsmmu::kZeroCopyEnd;
      CHECK(extOk || (b[2] >= kArenaBase && uint64_t(b[2]) + b[5] <= kArenaBase + kArenaBytes));
      if (b[10] & 1) {
        CHECK(flags == 3);
        ++releaseCount;
        b[10] = badRelease ? 0 : 1;
        pendingReleases.push_back(b);
        return 0;
      }
      CHECK(flags == 1);
      if (bt == 10)
        comvSizes.push_back(b[5]);
      if (bt == 5)
        ++partial;
      if (bt == 6) {
        CHECK(raw && resumed && b[5] == hg.dpb);
        ++dpbs;
      }
      if (bt == 2) {
        CHECK(raw && resumed && b[5] == hg.raw && b[7] == 0);
        raws.push_back(b);
        if(!allowExtRaw && hevc && raws.size()==(firmwareMinimum < 4u ? firmwareMinimum : 4u)) {
          b[7]=(hevcPicture&0x40)?0:hg.raw;b[8]=uint32_t(expectedToken);b[9]=uint32_t(expectedToken>>32);b[10]=0;
          reply({packet(0x01000009,0,2,5,b),packet(0x03000162,0,2,1,{hevcPicture})});
        }
      }
      if (bt == 1) {
        CHECK(input && (allowExtRaw || !raw) && b[5] == expectedInputCap && b[7] == expectedInput.size() && b[8] == uint32_t(expectedToken) && b[9] == uint32_t(expectedToken >> 32));
        CHECK(std::memcmp(arena.data() + b[2] - kArenaBase, expectedInput.data(), expectedInput.size()) == 0);
        ++inputCount;
        b[7] = 0;
        b[8] = b[9] = 0; // input completion metadata is not an echoed-timestamp contract; RAW is correlated strictly
        reply({packet(type, 0, 1, 5, b)});
        if (!dropPsc && !raw && hevc)
          reply({packet(0x0100000c,0,1,0),packet(0x03000103,0,1,1,{(hg.width<<16)|hg.height}),
            packet(0x03000105,0,1,13,{0,0}),packet(0x0300010f,0,1,1,{(depth<<16)|depth}),
            packet(0x03000124,0,1,1,{firmwareMinimum}),packet(0x03000107,0,1,9,{depth==10?2u:0u}),
            packet(0x03000108,0,1,9,{4}),packet(kHevcTier,0,1,9,{0}),packet(0x03000155,0,1,10,{0x14000003})});
      }
      return 0;
    }
    if (type == 0x01000006) {
      CHECK(flags == 7);
      ++stops;
      reply({packet(type, 1, port, 0)});
      return 0;
    }
    if (type == 0x01000004) {
      CHECK(flags == 7 && !port);
      ++closes;
      if (!dropClose) {
        reply({packet(type, 1, 0, 0)});
        if (late)
          reply({packet(0x03000162, 0, 2, 1, {1})});
      }
      return 0;
    }
    // Verify every payload category of the pinned property/subscription contract independently of the implementation's builder.
    if (type == 0x0100000b) {
      CHECK(flags == 3 && payload == 11 && (p[8] == 1 || p[8] == 2));
      subscriptions.emplace_back(p+8,p+p[0]/4);
    } else {
      CHECK(type > 0x03000000 && type < 0x03ffffff && flags == 0);
      properties.push_back({type,port,payload,p[8],p[0]>=40?p[9]:0});
    }
    return 0;
  }
};
struct Session : DecSession<Peer> {
  Session(Peer &p, Layout &l) : DecSession(p, l)
  {
    sessionId = kSessionId;
    l.cpu = p.arena.data();
  }
};
// A 320x256 HEVC session as prepareDecoder() (Sm8750Video.cpp) sets one up.
static void hevcSession(Peer &p, Layout &layout, Session &tx, uint32_t sid, uint32_t depth = 8)
{
  p.hevc = true;
  p.depth = depth;
  CHECK(p.hg.configure(caps::CodecId::Hevc, 320, 256, depth));
  CHECK(layout.initCodec(caps::CodecId::Hevc, 320, 256, depth));
  p.expectedInputCap = layout.inputBytes();
  tx.activeWidth = 320; tx.activeHeight = 256; tx.expectedDepth = depth;
  tx.expectedProfile = depth == 10 ? 2 : 0; tx.expectedLevel = 4; tx.expectedTier = 0;
  tx.psc.resolution = 0x01400100; tx.psc.depth = (depth << 16) | depth; tx.psc.profile = tx.expectedProfile;
  tx.psc.level = 4; tx.psc.tier = 0; tx.initialPsc = tx.psc;
  tx.sessionId = sid;
}
static void negative(unsigned kind)
{
  Peer p;
  Layout l;
  Session s(p, l);
  hevcSession(p, l, s, kSessionId);
  if (kind == 0) p.dropPsc = true;
  if (kind == 1) p.badRelease = true;
  if (kind == 2) p.dropClose = true;
  if (kind == 3) p.late = true;
  CHECK(s.nativeInput(kSessionId, kAccessUnit, sizeof kAccessUnit, kTimestamp));
  int rc = s.transaction();
  if (!rc) rc = s.pump();
  CHECK((rc != 0) == (kind < 2));
  s.shutdown();
  CHECK(s.r.error && p.hw.clock <= 8000000);
  // Failure never frees a buffer or the arena, even after an unacknowledged STOP or CLOSE.
  CHECK(p.dma.arena == p.arena.data() && l.find(Bitstream, 0)->capacity == l.inputBytes());
  if (kind == 0) CHECK(s.r.error == kErrHfiTimeout && s.r.failedStage == FirstPsc);
  if (kind == 1) CHECK(l.find(Bin, 0)->pendingRelease && !l.find(Bin, 0)->released);
  if (kind == 2) CHECK(!s.r.closed && s.r.close != 0);
}
static void malformed()
{
  Peer p;
  Layout l;
  CHECK(l.initCodec(caps::CodecId::Avc, 320, 240, 8));
  Session s(p,l);
  s.deadline = 100000;
  auto pkt = Peer::packet(0x03000162, 0, 2, 1, {1});
  std::vector<uint32_t> b = {68, kSessionId, 0, 0, 0, 0, 0, 1};
  b.insert(b.end(), pkt.begin(), pkt.end());
  CHECK(s.validate(b.data(), 68));
  for (unsigned i = 0; i < 68; ++i)
    CHECK(!s.validate(b.data(), i));
  auto bad = b;
  bad[7] = 0;
  CHECK(!s.validate(bad.data(), 68));
  bad = b;
  bad[8] = 35;
  CHECK(!s.validate(bad.data(), 68));
  bad = b;
  bad[11] = 13;
  CHECK(!s.validate(bad.data(), 68));
  bad = b;
  bad[12] = 3;
  CHECK(!s.validate(bad.data(), 68));
  bad = b;
  bad[1] = 42;
  CHECK(s.receive(bad.data(), 68) != 0);
  // Wrong bank/offset/session, duplicate buffer return and unsanctioned release cannot mutate a live entry.
  Peer q;
  Session u(q,l);
  u.deadline = 100000;
  u.rawStarted = true;
  auto &raw = *l.find(Raw, 0);
  raw.queued = true;
  std::vector<uint32_t> v = {2, 0, raw.iova(), 0, 0, raw.size, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0};
  auto bp = Peer::packet(0x01000009, 0, 2, 5, v);
  std::vector<uint32_t> bb = {128, kSessionId, 0, 0, 0, 0, 0, 1};
  bb.insert(bb.end(), bp.begin(), bp.end());
  CHECK(u.receive(bb.data(), 128) != 0 && !raw.released);
}
// Sessions share one message queue: whichever session pumps hands every other session its own messages; an error in one
// message ends only the session it names, a message for no open session is dropped, and a system error ends every session.
static void routingTests()
{
  Peer p;
  Layout la, lb;
  CHECK(la.initCodec(caps::CodecId::Avc, 320, 240, 8) && lb.initCodec(caps::CodecId::Avc, 320, 240, 8));
  Session a(p, la), b(p, lb);
  a.sessionId = 0x56360001;
  b.sessionId = 0x56360002;
  CHECK(p.router.add(a.sessionId, &a, &Session::routed) && p.router.add(b.sessionId, &b, &Session::routed));
  a.deadline = b.deadline = UINT64_MAX;
  // A session error for b, read by a's pump, ends b only: b closes by STOP/CLOSE (sessionRecoverable), a goes on.
  p.reply({Peer::packet(Stop, 4, 1, 0)}, b.sessionId);
  p.reply({Peer::packet(Stop, 4, 1, 0)}, 0x56360003);
  CHECK(a.pump() == 0 && !a.r.error && b.r.error == kErrHfi && !b.coreFatal);
  CHECK(p.router.delivered == 1 && p.router.dropped == 1);
  CHECK(b.sessionRecoverable() && a.sessionRecoverable());
  CHECK(b.pump() == kErrHfi && b.pump() == 0 && a.pump() == 0);
  // Either session's pump serves the other.
  p.reply({Peer::packet(Stop, 4, 1, 0)}, a.sessionId);
  CHECK(b.pump() == 0 && p.router.delivered == 2);
  CHECK(a.r.error == kErrHfi && a.pump() == kErrHfi && a.pump() == 0);
  // A session's route ends with it; its late messages are dropped.
  {
    Session c(p, lb);
    c.sessionId = 0x56360004;
    CHECK(p.router.add(c.sessionId, &c, &Session::routed));
  }
  p.reply({Peer::packet(Stop, 4, 1, 0)}, 0x56360004);
  CHECK(a.pump() == 0 && p.router.dropped == 2 && p.router.delivered == 2);
  // A routed session error (0x04000001) handled directly via shutdown(true, true) without a prior b.pump()
  // must clear stale routedError and close cleanly by STOP/CLOSE instead of aborting.
  {
    b.openSent = b.inputStarted = true;
    p.opened = true;
    p.activeSid = b.sessionId;
    const unsigned stopsBefore = p.stops, closesBefore = p.closes;
    p.reply({Peer::packet(0x04000001, 4, 1, 0)}, b.sessionId);
    CHECK(a.pump() == 0 && b.r.error == kErrHfi && b.routedError == kErrHfi && !b.coreFatal);
    CHECK(b.sessionRecoverable());
    CHECK(b.shutdown(true, true) == 0 && b.r.closed && p.stops == stopsBefore + 1 && p.closes == closesBefore + 1);
    b.openSent = b.inputStarted = b.r.closed = false;
    b.r.error = 0;
  }
  // At most one route per session the core admits.
  std::vector<std::unique_ptr<Session>> more;
  for (unsigned i = 2; i < vload::kMaxSessions; ++i) {
    more.emplace_back(new Session(p, lb));
    CHECK(p.router.add(0x56360100 + i, more.back().get(), &Session::routed));
  }
  Session extra(p, lb);
  CHECK(!p.router.add(0x56360200, &extra, &Session::routed));
  // A system error, read by whichever session pumps, ends every session.
  std::vector<uint32_t> sys = {64, 0, 0xdddd, 0, 0, 0, 0, 1};
  const auto error = Peer::packet(0x05000001, 8, 0, 0);
  sys.insert(sys.end(), error.begin(), error.end());
  CHECK(hfi::write(p.mem, hfi::kMsgq, sys.data(), sys[0], [] {}) == 0);
  CHECK(a.pump() == kErrSysError && a.coreFatal && p.router.fatal == kErrSysError);
  CHECK(b.pump() == kErrSysError && b.coreFatal);
  CHECK(!a.sessionRecoverable() && !b.sessionRecoverable());
}
static void generalGeometryTests() {
  Peer p;Layout layout;CHECK(layout.initCodec(caps::CodecId::Avc,1920,1088,8));Session tx(p,layout);
  tx.activeWidth=1920;tx.activeHeight=1080;
  tx.expectedProfile=4;tx.expectedLevel=11;
  tx.psc.resolution=0x07800440;tx.psc.crop[0]=0;tx.psc.crop[1]=8;
  tx.psc.returned=0x2a;
  tx.psc.poc=tx.expectedPoc;tx.psc.profile=4;tx.psc.level=11;tx.psc.n=16;
  CHECK(tx.pscSupported());
  tx.psc.returned=0x0a;CHECK(!tx.pscSupported());tx.psc.returned=0x2a;
  tx.psc.n=17;CHECK(!tx.pscSupported());tx.psc.n=16;
  tx.psc.crop[1]=7;CHECK(!tx.pscSupported());tx.psc.crop[1]=10;CHECK(!tx.pscSupported());
  tx.psc.crop[1]=8;CHECK(tx.adoptPscGeometry());
  tx.psc.resolution=0x07800438;tx.psc.crop[1]=0;
  CHECK(tx.pscSupported() && tx.adoptPscGeometry());
  CHECK(layout.geo.stride==1920 && layout.geo.scanlines==1088 && layout.rawBytes()==3133440);
  CHECK(layout.find(Raw,3)->size==3133440 && layout.find(Dpb,15)->size==3153920);
  std::vector<uint64_t> words(vsmmu::kMaxSessionTablePages*512),pages(kArenaPages),uc(vsmmu::kUcPages);
  for(unsigned i=0;i<pages.size();++i)pages[i]=0x900000000ull+4096ull*i;
  for(unsigned i=0;i<uc.size();++i)uc[i]=0x8d0000000ull+4096ull*i;
  vsmmu::Tables tables{words.data(),0x8e0000000ull,vsmmu::kMaxSessionTablePages};
  CHECK(vsmmu::build(tables,uc.data(),unsigned(uc.size()),0x8e1000000ull));
  CHECK(buildArena(tables,layout,pages.data()));
  // Exercise the newly added L3 tables beyond the old 64 MiB aperture.
  const auto *last=layout.find(Dpb,15);CHECK(last && last->off>64*1024*1024);
  CHECK(vsmmu::walk(tables,last->iova()+last->capacity-1)==pages[(last->off+last->capacity-1)/4096]+((last->capacity-1)&4095));
  CHECK(!vsmmu::walk(tables,last->iova()+((last->capacity+16383)&~16383u)));
  CHECK(!vsmmu::walk(tables,kArenaBase+kArenaBytes));
  // refs=16 H.264 stream (minDpb=16) reserves 20 DPB slots so firmware PSC N=18 passes cleanly.
  {
    Peer p16;Layout l16;CHECK(l16.initCodec(caps::CodecId::Avc,1920,1088,8,16));
    Session tx16(p16,l16);
    tx16.activeWidth=1920;tx16.activeHeight=1080;
    tx16.expectedProfile=4;tx16.expectedLevel=15;
    tx16.psc.resolution=0x07800440;tx16.psc.crop[0]=0;tx16.psc.crop[1]=8;
    tx16.psc.returned=0x2a;tx16.psc.poc=0;tx16.psc.profile=4;tx16.psc.level=15;tx16.psc.n=18;
    CHECK(tx16.pscSupported() && tx16.dpbQueueCount()==18 && tx16.rawQueueCount()==4);
    tx16.psc.n=21;CHECK(!tx16.pscSupported());
  }
}
static void hevcProtocolTests() {
  // The independent peer returns HEVC-only PSC fields and firmware N, then an
  // owned RAW without DRAIN. It is a protocol test, not firmware decode proof.
  for(uint32_t depth : {8u,10u})for(uint32_t kind : {1u,0x10u,0x20u,0x40u}) {
    Peer p;p.hevc=true;p.depth=depth;p.hevcPicture=kind;p.firmwareMinimum=6;
    CHECK(p.hg.configure(caps::CodecId::Hevc,320,256,depth));
    Layout layout;CHECK(layout.initCodec(caps::CodecId::Hevc,320,256,depth));p.expectedInputCap=layout.inputBytes();Session tx(p,layout);
    for(unsigned i=0;i<layout.rawCount;++i) {
      const auto &raw=*layout.find(Raw,i);
      std::fill(p.arena.begin()+raw.off,p.arena.begin()+raw.off+raw.capacity,0x5c);
    }
    tx.activeWidth=320;tx.activeHeight=256;tx.expectedDepth=depth;
    tx.expectedProfile=depth==10?2:0;tx.expectedLevel=4;tx.expectedTier=0;
    tx.psc.resolution=0x01400100;tx.psc.depth=(depth<<16)|depth;tx.psc.profile=tx.expectedProfile;
    tx.psc.level=4;tx.psc.tier=0;tx.initialPsc=tx.psc;
    tx.sessionId=0x5635abcd;
    CHECK(tx.prepareInput()==0 && p.inputCount==0 && !p.raw && tx.ledger.pending==0);
    p.hw.clock+=10000000;
    CHECK(tx.pump()==0 && tx.deadline==UINT64_MAX);
    CHECK(tx.nativeInput(0x5635abcd,kAccessUnit,sizeof kAccessUnit,kTimestamp));
    CHECK(tx.transaction()==0 && tx.pump()==0);
    bool pristine=true;
    for(unsigned i=0;i<layout.rawCount;++i) {
      const auto &raw=*layout.find(Raw,i);
      for(unsigned j=0;j<raw.capacity;++j)pristine&=p.arena[raw.off+j]==0x5c;
    }
    CHECK(pristine); // this peer returns FBD metadata without writing pixels
    CHECK(tx.psc.n==6 && tx.psc.returned==0x7ae && tx.r.psc==1 && tx.r.decoded==1);
    CHECK(p.partial==2 && p.releaseCount==5 && p.dpbs==6 && p.raws.size()==4);
    CHECK(p.comvCounts==std::vector<uint32_t>({4,6}));
    Session::OutputFrame output;CHECK(tx.popOutput(output));
    CHECK(output.token==kTimestamp && output.bytes==((kind&0x40)?0:p.hg.raw));
    CHECK(tx.releaseOutput(output.index,output.token)==0);
    bool codec=false,format=false,stride=false,tier=false;
    for(const auto &v:p.properties) {
      if(v[0]==0x03000100)codec=v[3]==3 && v[2]==9;
      if(v[0]==0x03000101)format=v[3]==(depth==10?3u:1u);
      if(v[0]==0x03000104)stride=v[3]==((p.hg.stride/(depth==10?2:1))<<16|p.hg.scanlines);
      if(v[0]==kHevcTier)tier=true;
      CHECK(v[0]!=0x03000120 && v[0]!=0x03000128);
    }
    CHECK(codec&&format&&stride&&tier);
    for(const auto &v:p.subscriptions)for(unsigned i=1;i<v.size();++i)CHECK(v[i]!=0x03000120 && v[i]!=0x03000128);
    CHECK(tx.shutdown()==0 && tx.r.stopRaw && tx.r.stopInput && tx.r.closed);
  }
  // A 4K10 returned PSC may shrink coded2176 to2160 only if all capacities
  // still fit. Only buffer/format-sizing fields (resolution, crop, depth, N)
  // are required; profile/level/tier are adopted like Linux iris.
  Peer p;Layout layout;CHECK(layout.initCodec(caps::CodecId::Hevc,3840,2176,10));Session tx(p,layout);
  tx.activeWidth=3840;tx.activeHeight=2160;tx.expectedDepth=10;tx.expectedProfile=2;tx.expectedLevel=11;tx.expectedTier=1;
  tx.psc.resolution=(3840u<<16)|2160;tx.psc.depth=0x000a000a;tx.psc.profile=2;tx.psc.level=11;tx.psc.tier=1;tx.psc.n=layout.maxN();tx.psc.returned=0x7ae;
  CHECK(tx.pscSupported());
  for(unsigned bit:{1u,3u,5u}) {tx.psc.returned^=1u<<bit;CHECK(!tx.pscSupported());tx.psc.returned^=1u<<bit;}
  for(unsigned bit:{2u,7u,8u,10u}) {tx.psc.returned^=1u<<bit;CHECK(tx.pscSupported());tx.psc.returned^=1u<<bit;}
  tx.psc.n=layout.maxN()+1;CHECK(!tx.pscSupported());tx.psc.n=layout.maxN();
  tx.psc.depth=0x00080008;CHECK(!tx.pscSupported());tx.psc.depth=0x000a000a;
  tx.psc.tier=0;CHECK(tx.pscSupported());tx.psc.tier=1;
  CHECK(tx.adoptPscGeometry() && tx.rawPixelStride()==3840 && tx.rawStride()==7680 && layout.rawBytes()==25067520);
  // Rejected PSC still preserves both crop words and the full returned mask
  // before the first-error line; this is the evidence needed on the first boot.
  Peer bad;Layout small;CHECK(small.initCodec(caps::CodecId::Hevc,320,256,8));Session rejected(bad,small);
  rejected.activeWidth=320;rejected.activeHeight=256;
  rejected.r.stage=FirstPsc;rejected.deadline=UINT64_MAX;
  bad.reply({Peer::packet(Settings,0,1,0),Peer::packet(0x03000103,0,1,1,{0x01400100}),
    Peer::packet(0x03000105,0,1,13,{0,2}),Peer::packet(0x0300010f,0,1,1,{0x00080008}),
    Peer::packet(0x03000124,0,1,1,{6}),Peer::packet(0x03000107,0,1,9,{0}),
    Peer::packet(0x03000108,0,1,9,{4}),Peer::packet(kHevcTier,0,1,9,{0})},rejected.sessionId);
  CHECK(rejected.pump()==kErrHfi && rejected.r.psc==0);
  const auto observed=bad.hw.log.find("V11 PSC observed codec 2 port 1 returned 000005ae res 01400100 crop 00000000/00000002 depth 00080008 N 6 profile 0 level 4 tier 0");
  CHECK(observed!=std::string::npos && observed<bad.hw.log.find("V4 first-error"));
}
static void vp9AndAv1SessionTests() {
  // 1. VP9: verify HFI codec ID 5, STAGE_2 for iris_res_is_less_than(...,1280,720)==false (even 1280x540),
  //    PARTIAL queued, 16 DPB / 4 RAW, NOSHOW FBD drops+requeues RAW keeping caller token, and EBD NO_OUTPUT.
  {
    Peer p; p.expectedReleases = 3;
    Layout layout; CHECK(layout.initCodec(caps::CodecId::Vp9, 1280, 540, 8));
    p.hg = layout.geo;
    Session tx(p,layout);
    tx.activeWidth = 1280; tx.activeHeight = 540; tx.expectedDepth = 8;
    tx.expectedProfile = 0; tx.expectedLevel = 8;
    tx.psc.resolution = (1280u << 16) | 540u; tx.psc.depth = 0x00080008; tx.psc.n = 9;
    tx.psc.crop[0] = 0; tx.psc.crop[1] = 0; tx.initialPsc = tx.psc;
    CHECK(tx.prepareInput() == 0);
    bool seenCodec5 = false, seenStage2 = false, seenNoOutputSub = false, seenColor = false;
    bool seenDefaultRes = false;
    uint32_t prePscLineSize = 0;
    for (const auto &v : p.properties) {
      if (v[0] == 0x03000100) { CHECK(v[3] == hfi::kHfiCodecDecodeVp9); seenCodec5 = true; }
      if (v[0] == 0x03000103) { CHECK(v[3] == ((kDefaultWidth << 16) | kDefaultHeight)); seenDefaultRes = true; }
      if (v[0] == 0x0300010a) { CHECK(v[3] == 2); seenStage2 = true; }
      if (v[0] == 0x03000155) seenColor = true;
      CHECK(v[0] != 0x03000193 && v[0] != 0x03000120 && v[0] != 0x03000128 && v[0] != kHevcTier);
    }
    for (const auto &v : p.subscriptions)
      if (v.size() >= 2 && v[0] == 2 && v[1] == hfi::kHfiPropNoOutput) seenNoOutputSub = true;
    CHECK(seenCodec5 && seenDefaultRes && seenStage2 && !seenColor && seenNoOutputSub);
    CHECK(layout.find(Line, 0));
    CodecGeometry defVp9; CHECK(defVp9.configure(caps::CodecId::Vp9, kDefaultWidth, kDefaultHeight, 8));
    prePscLineSize = layout.find(Line, 0)->size;
    CHECK(prePscLineSize == defVp9.line);
    CHECK(layout.find(Partial, 0) && layout.find(Partial, 0)->queued && layout.find(Partial, 0)->size == defVp9.partial);

    // Whole VP9 superframe [altref+show] with caller token: altref triggers NOSHOW FBD which re-queues
    // RAW and keeps token in ledger; subsequent shown FBD delivers picture cleanly.
    p.raw = p.resumed = true;
    tx.r.stage = Output; tx.psc = tx.initialPsc; tx.rawStarted = true;
    auto *bRaw = layout.find(Raw, 0); bRaw->queued = true;
    const uint64_t sfTok = 88888;
    CHECK(tx.ledger.accept(sfTok) && tx.ledger.submit(sfTok, 0));
    std::vector<uint32_t> noshowBuf = {Raw, 0, bRaw->iova(), 0, 0, bRaw->size, 0, 0, uint32_t(sfTok), uint32_t(sfTok >> 32), 0, 0, 0, 0, 0, 0};
    p.reply({Peer::packet(0x01000009, 0, 2, 5, noshowBuf), Peer::packet(0x03000162, 0, 2, 1, {hfi::kHfiPictureNoshow})}, tx.sessionId);
    CHECK(tx.pump() == 0 && bRaw->queued && tx.outputCount == 0 && tx.ledger.find(sfTok));
    auto shownBuf = noshowBuf; shownBuf[7] = layout.rawBytes(); bRaw->queued = true;
    p.reply({Peer::packet(0x01000009, 0, 2, 5, shownBuf), Peer::packet(0x03000162, 0, 2, 1, {2})}, tx.sessionId);
    CHECK(tx.pump() == 0 && tx.outputCount == 1);
    Session::OutputFrame out;
    CHECK(tx.popOutput(out) && out.token == sfTok && out.index == 0 && out.bytes == layout.rawBytes());
    CHECK(tx.releaseOutput(out.index, out.token) == 0);

    // Standalone HFI_PROP_NO_OUTPUT on EBD still emits index ~0u noOutput cleanly.
    const uint64_t visTok = 77777;
    CHECK(tx.ledger.accept(visTok) && tx.ledger.submit(visTok, 1));
    auto *bIn = layout.find(Bitstream, 1); bIn->queued = true;
    std::vector<uint32_t> ebdBuf = {Bitstream, 1, bIn->iova(), 0, 0, bIn->size, 0, 0, uint32_t(visTok), uint32_t(visTok >> 32), 0, 0, 0, 0, 0, 0};
    p.reply({Peer::packet(hfi::kHfiPropNoOutput, 0, 1, 0), Peer::packet(0x01000009, 0, 1, 5, ebdBuf)}, tx.sessionId);
    CHECK(tx.pump() == 0);
    CHECK(tx.popOutput(out) && out.token == visTok && out.index == ~0u && out.bytes == 0);
    CHECK(tx.ledger.retire(visTok));
  }
  // 1b. VP9 4K PSC from run-d49 (codec 3 port 1 returned 000001ae res 0f000870 crop 0/0 depth 00080008 N 11)
  //     and VP9 1080p PSC with omitted CROP_OFFSETS (returned 000001aa) when coded 1920x1088 -> active 1920x1080.
  {
    Peer p;
    Layout layout; CHECK(layout.initCodec(caps::CodecId::Vp9, 3840, 2160, 8, 9));
    Session tx(p,layout);
    tx.activeWidth = 3840; tx.activeHeight = 2160; tx.expectedDepth = 8;
    tx.expectedProfile = 0; tx.expectedLevel = 8; tx.expectedTier = 0;
    tx.r.stage = FirstPsc; tx.deadline = UINT64_MAX;
    p.reply({Peer::packet(Settings, 0, 1, 0),
             Peer::packet(0x03000103, 0, 1, 1, {0x0f000870u}),
             Peer::packet(0x03000105, 0, 1, 13, {0u, 0u}),
             Peer::packet(0x0300010f, 0, 1, 1, {0x00080008u}),
             Peer::packet(0x03000124, 0, 1, 1, {11u}),
             Peer::packet(0x03000107, 0, 1, 9, {0u}),
             Peer::packet(0x03000108, 0, 1, 9, {8u})}, tx.sessionId);
    CHECK(tx.pump() == 0 && tx.r.psc == 1);
    CHECK(tx.psc.returned == 0x000001aeu && tx.psc.n == 11u);
    CHECK(tx.adoptPscGeometry() && tx.dpbQueueCount() == 11u && tx.rawQueueCount() == 4u);

    Peer p1080;
    Layout l1080; CHECK(l1080.initCodec(caps::CodecId::Vp9, 1920, 1088, 8, 9));
    Session tx1080(p1080,l1080);
    tx1080.activeWidth = 1920; tx1080.activeHeight = 1080; tx1080.expectedDepth = 8;
    tx1080.expectedProfile = 0; tx1080.expectedLevel = 6; tx1080.expectedTier = 0;
    tx1080.initialPsc.crop[0] = 0; tx1080.initialPsc.crop[1] = 8; // stale coded-height padding from prepare
    tx1080.r.stage = FirstPsc; tx1080.deadline = UINT64_MAX;
    p1080.reply({Peer::packet(Settings, 0, 1, 0),
                 Peer::packet(0x03000103, 0, 1, 1, {(1920u << 16) | 1080u}),
                 Peer::packet(0x0300010f, 0, 1, 1, {0x00080008u}),
                 Peer::packet(0x03000124, 0, 1, 1, {11u}),
                 Peer::packet(0x03000107, 0, 1, 9, {0u}),
                 Peer::packet(0x03000108, 0, 1, 9, {6u})}, tx1080.sessionId);
    CHECK(tx1080.pump() == 0 && tx1080.r.psc == 1);
    CHECK(tx1080.psc.returned == 0x000001aau && tx1080.psc.crop[0] == 0u && tx1080.psc.crop[1] == 0u);
    CHECK(tx1080.adoptPscGeometry() && tx1080.dpbQueueCount() == 11u && tx1080.rawQueueCount() == 4u);
  }
  // 2. AV1: verify HFI codec ID 7, STAGE_1 for <1280x720, DRAP & OP_POINT props, WORST_* output sub, 11 DPB / 4 RAW, PARTIAL buf,
  //    post-PSC COMV uses fw_min_count (psc.n), and AV1 NOSHOW FBD shares the exact VP9 drop/requeue rule.
  {
    Peer p; p.expectedReleases = 4;
    Layout layout; CHECK(layout.initCodec(caps::CodecId::Av1, 640, 480, 10));
    p.hg = layout.geo;
    Session tx(p,layout);
    tx.activeWidth = 640; tx.activeHeight = 480; tx.expectedDepth = 10;
    tx.expectedProfile = 0; tx.expectedLevel = 8; tx.expectedTier = 0;
    tx.psc.resolution = (640u << 16) | 480u; tx.psc.depth = 0x000a000a; tx.psc.n = 11; tx.initialPsc = tx.psc;
    CHECK(tx.prepareInput() == 0);
    bool seenCodec7 = false, seenStage1 = false, seenDrap = false, seenOpPoint = false, seenDefaultRes = false;
    for (const auto &v : p.properties) {
      if (v[0] == 0x03000100) { CHECK(v[3] == hfi::kHfiCodecDecodeAv1); seenCodec7 = true; }
      if (v[0] == 0x03000103) { CHECK(v[3] == ((kDefaultWidth << 16) | kDefaultHeight)); seenDefaultRes = true; }
      if (v[0] == 0x0300010a) { CHECK(v[3] == 1); seenStage1 = true; }
      if (v[0] == hfi::kHfiPropAv1DrapConfig) { CHECK(v[3] == 0); seenDrap = true; }
      if (v[0] == hfi::kHfiPropAv1OpPoint) { CHECK(v[3] == 0); seenOpPoint = true; }
    }
    CHECK(seenCodec7 && seenDefaultRes && seenStage1 && seenDrap && seenOpPoint);
    CodecGeometry defAv1; CHECK(defAv1.configure(caps::CodecId::Av1, kDefaultWidth, kDefaultHeight, 10));
    CHECK(layout.find(Partial, 0) && layout.find(Partial, 0)->queued && layout.find(Partial, 0)->size == defAv1.partial);
    CHECK(layout.find(Comv, 0) && layout.find(Comv, 0)->queued && layout.find(Comv, 0)->size == defAv1.scratchBytes(1, 11));
    CHECK(!layout.find(NonComv, 0));
    CHECK(tx.dpbQueueCount() == 11 && tx.rawQueueCount() == 4);

    // AV1 NOSHOW FBD during Output drops RAW + retains token until shown frame.
    p.raw = p.resumed = true;
    tx.r.stage = Output; tx.rawStarted = true;
    auto *bRaw = layout.find(Raw, 0); bRaw->queued = true;
    const uint64_t av1Tok = 99999;
    CHECK(tx.ledger.accept(av1Tok) && tx.ledger.submit(av1Tok, 0));
    std::vector<uint32_t> noshowBuf = {Raw, 0, bRaw->iova(), 0, 0, bRaw->size, 0, 0, uint32_t(av1Tok), uint32_t(av1Tok >> 32), 0, 0, 0, 0, 0, 0};
    p.reply({Peer::packet(0x01000009, 0, 2, 5, noshowBuf), Peer::packet(0x03000162, 0, 2, 1, {hfi::kHfiPictureNoshow})}, tx.sessionId);
    CHECK(tx.pump() == 0 && bRaw->queued && tx.outputCount == 0 && tx.ledger.find(av1Tok));
    // Streaming non-LAST empty RAW without NOSHOW recycles RAW and preserves pending token.
    auto emptyBuf = noshowBuf; emptyBuf[8] = 0; emptyBuf[9] = 0;
    p.reply({Peer::packet(0x01000009, 0, 2, 5, emptyBuf), Peer::packet(0x03000162, 0, 2, 1, {0})}, tx.sessionId);
    CHECK(tx.pump() == 0 && bRaw->queued && tx.outputCount == 0 && tx.ledger.find(av1Tok));
    auto shownBuf = noshowBuf; shownBuf[7] = layout.rawBytes(); bRaw->queued = true;
    p.reply({Peer::packet(0x01000009, 0, 2, 5, shownBuf), Peer::packet(0x03000162, 0, 2, 1, {1})}, tx.sessionId);
    CHECK(tx.pump() == 0 && tx.outputCount == 1);
    Session::OutputFrame out;
    CHECK(tx.popOutput(out) && out.token == av1Tok && out.index == 0);
    CHECK(tx.releaseOutput(out.index, out.token) == 0 && tx.ledger.ebd(0));

    // AV1 hidden-frame-only TU (kFlagNoShow) retires cleanly as null-image output on NOSHOW or empty RAW.
    for (uint32_t picKind : {hfi::kHfiPictureNoshow, 0u}) {
      const uint64_t hiddenTok = 100001 + picKind;
      CHECK(tx.ledger.accept(hiddenTok, 1u | stream::kFlagNoShow) && tx.ledger.submit(hiddenTok, 0));
      bRaw->queued = true;
      std::vector<uint32_t> hiddenBuf = {Raw, 0, bRaw->iova(), 0, 0, bRaw->size, 0, 0, uint32_t(hiddenTok), uint32_t(hiddenTok >> 32), 0, 0, 0, 0, 0, 0};
      p.reply({Peer::packet(0x01000009, 0, 2, 5, hiddenBuf), Peer::packet(0x03000162, 0, 2, 1, {picKind})}, tx.sessionId);
      CHECK(tx.pump() == 0 && tx.outputCount == 1);
      CHECK(tx.popOutput(out) && out.token == hiddenTok && out.index == 0 && out.bytes == 0);
      CHECK(tx.releaseOutput(out.index, out.token) == 0 && tx.ledger.ebd(0) && !tx.ledger.find(hiddenTok));
    }

    // AV1 HFI_PICTURE_S (0x80) and show_existing_frame (picture == 0 with full RAW) both complete cleanly.
    for (uint32_t picKind : {hfi::kHfiPictureS, 0u}) {
      const uint64_t picTok = 200001 + picKind;
      CHECK(tx.ledger.accept(picTok) && tx.ledger.submit(picTok, 0));
      bRaw->queued = true;
      std::vector<uint32_t> fullBuf = {Raw, 0, bRaw->iova(), 0, 0, bRaw->size, 0, layout.rawBytes(), uint32_t(picTok), uint32_t(picTok >> 32), 0, 0, 0, 0, 0, 0};
      p.reply({Peer::packet(0x01000009, 0, 2, 5, fullBuf), Peer::packet(0x03000162, 0, 2, 1, {picKind})}, tx.sessionId);
      CHECK(tx.pump() == 0 && tx.outputCount == 1);
      CHECK(tx.popOutput(out) && out.token == picTok && out.index == 0 && out.bytes == layout.rawBytes());
      CHECK(tx.releaseOutput(out.index, out.token) == 0 && tx.ledger.ebd(0));
    }
  }
}
static void hevcSPictureAndEmptyRawTests() {
  Peer p; p.hevc = true; p.depth = 8; p.hevcPicture = hfi::kHfiPictureS; p.firmwareMinimum = 4;
  CHECK(p.hg.configure(caps::CodecId::Hevc, 320, 256, 8));
  Layout layout; CHECK(layout.initCodec(caps::CodecId::Hevc, 320, 256, 8));
  p.expectedInputCap = layout.inputBytes();
  Session tx(p,layout);
  tx.activeWidth = 320; tx.activeHeight = 256; tx.expectedDepth = 8;
  tx.expectedProfile = 0; tx.expectedLevel = 4; tx.expectedTier = 0;
  tx.psc.resolution = 0x01400100; tx.psc.depth = 0x00080008; tx.psc.profile = 0;
  tx.psc.level = 4; tx.psc.tier = 0; tx.initialPsc = tx.psc;
  tx.sessionId = 0x5635abcd;
  CHECK(tx.prepareInput() == 0 && tx.nativeInput(0x5635abcd, kAccessUnit, sizeof kAccessUnit, kTimestamp));
  CHECK(tx.transaction() == 0 && tx.pump() == 0);
  Session::OutputFrame out;
  CHECK(tx.popOutput(out) && out.token == kTimestamp && out.bytes == p.hg.raw);
  CHECK(tx.releaseOutput(out.index, out.token) == 0);
  // Non-LAST empty RAW without NOSHOW recycles RAW on HEVC as well.
  auto *bRaw = layout.find(Raw, 0); bRaw->queued = true;
  std::vector<uint32_t> emptyBuf = {Raw, 0, bRaw->iova(), 0, 0, bRaw->size, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
  p.reply({Peer::packet(0x01000009, 0, 2, 5, emptyBuf), Peer::packet(0x03000162, 0, 2, 1, {0})}, tx.sessionId);
  CHECK(tx.pump() == 0 && bRaw->queued && tx.outputCount == 0);
  CHECK(tx.shutdown() == 0);
}
static void zeroCopySessionRoutingTests() {
  Peer p; p.hevc = true; p.depth = 8; p.hevcPicture = 1; p.firmwareMinimum = 4; p.expectedReleases = 5; p.allowExtRaw = true;
  p.expectedToken = 100;
  p.expectedInput.assign(kAccessUnit, kAccessUnit + sizeof kAccessUnit);
  CHECK(p.hg.configure(caps::CodecId::Hevc, 320, 256, 8));
  Layout layout; CHECK(layout.initCodec(caps::CodecId::Hevc, 320, 256, 8));
  p.expectedInputCap = layout.inputBytes();
  Session tx(p,layout);
  tx.initialRawCount = 2;
  tx.activeWidth = 320; tx.activeHeight = 256; tx.expectedDepth = 8;
  tx.expectedProfile = 0; tx.expectedLevel = 4; tx.expectedTier = 0;
  tx.psc.resolution = 0x01400100; tx.psc.depth = 0x00080008; tx.psc.profile = 0;
  tx.psc.level = 4; tx.psc.tier = 0; tx.initialPsc = tx.psc;
  tx.sessionId = 0x5635cafe;
  CHECK(tx.prepareInput() == 0);
  CHECK(tx.nativeInput(0x5635cafe, kAccessUnit, sizeof kAccessUnit, 100));
  CHECK(tx.transaction() == 0);
  CHECK(p.raws.size() == 2 && tx.findFreeRaw() == 2);
  // Deliver warmup frame 0 and release without requeue -> 1 arena RAW in VPU, slot 0 free.
  auto *b0 = layout.find(Raw, 0);
  std::vector<uint32_t> fbd0 = {Raw, 0, b0->iova(), 0, 0, b0->size, 0, layout.rawBytes(), 100, 0, 0, 0, 0, 0, 0, 0};
  p.reply({Peer::packet(0x01000009, 0, 2, 5, fbd0), Peer::packet(0x03000162, 0, 2, 1, {1})}, tx.sessionId);
  CHECK(tx.pump() == 0);
  Session::OutputFrame out;
  CHECK(tx.popOutput(out) && out.index == 0 && out.zeroCopySlot == -1);
  CHECK(tx.releaseOutput(out.index, out.token, 0, -1, false) == 0 && !b0->queued);
  CHECK(tx.findFreeRaw() == 0);

  // Requeue slot 0 with L1[1] external IOVA/slot and verify FBD propagates zeroCopySlot.
  const uint32_t zcIova = vsmmu::kZeroCopyBase;
  CHECK(tx.requeueRaw(0, zcIova, 3) == 0 && b0->queued && b0->iova() == zcIova && b0->extSlot == 3);
  CHECK(tx.ledger.accept(200) && tx.ledger.submit(200, 0));
  std::vector<uint32_t> zcFbd = {Raw, 0, zcIova, 0, 0, b0->size, 0, layout.rawBytes(), 200, 0, 0, 0, 0, 0, 0, 0};
  p.reply({Peer::packet(0x01000009, 0, 2, 5, zcFbd), Peer::packet(0x03000162, 0, 2, 1, {1})}, tx.sessionId);
  CHECK(tx.pump() == 0);
  CHECK(tx.popOutput(out) && out.token == 200 && out.index == 0 && out.zeroCopySlot == 3);
  CHECK(tx.releaseOutput(out.index, out.token, 0, -1, false) == 0 && !b0->queued && b0->iova() == kArenaBase + b0->off);

  CHECK(tx.shutdown() == 0);
}
static void directZeroWarmupTests() {
  Peer p; p.hevc = true; p.depth = 8; p.hevcPicture = 1; p.firmwareMinimum = 4; p.expectedReleases = 5; p.allowExtRaw = true;
  p.expectedToken = 100;
  p.expectedInput.assign(kAccessUnit, kAccessUnit + sizeof kAccessUnit);
  CHECK(p.hg.configure(caps::CodecId::Hevc, 320, 256, 8));
  Layout layout; CHECK(layout.initCodec(caps::CodecId::Hevc, 320, 256, 8));
  p.expectedInputCap = layout.inputBytes();
  Session tx(p,layout);
  tx.initialRawCount = 0;
  tx.activeWidth = 320; tx.activeHeight = 256; tx.expectedDepth = 8;
  tx.expectedProfile = 0; tx.expectedLevel = 4; tx.expectedTier = 0;
  tx.psc.resolution = 0x01400100; tx.psc.depth = 0x00080008; tx.psc.profile = 0;
  tx.psc.level = 4; tx.psc.tier = 0; tx.initialPsc = tx.psc;
  tx.sessionId = 0x5635d001;
  CHECK(tx.prepareInput() == 0);
  CHECK(tx.nativeInput(0x5635d001, kAccessUnit, sizeof kAccessUnit, 100));
  CHECK(tx.transaction() == 0);
  // Zero-warmup: nothing queued at Port 2 Start; slot 0 is immediately free for direct bind.
  CHECK(p.raws.empty() && tx.findFreeRaw() == 0);
  auto *b0 = layout.find(Raw, 0);
  const uint32_t zcIova1 = vsmmu::kZeroCopyBase;
  CHECK(tx.requeueRaw(0, zcIova1, 1) == 0 && p.raws.size() == 1 && b0->queued && b0->iova() == zcIova1 && b0->extSlot == 1);

  // NOSHOW on external RAW keeps the same external IOVA/slot when re-queued, then visible FBD delivers it.
  std::vector<uint32_t> noshow = {Raw, 0, zcIova1, 0, 0, b0->size, 0, 0, 100, 0, 0, 0, 0, 0, 0, 0};
  p.reply({Peer::packet(0x01000009, 0, 2, 5, noshow), Peer::packet(0x03000162, 0, 2, 1, {0x40})}, tx.sessionId);
  CHECK(tx.pump() == 0);
  Session::OutputFrame out;
  CHECK(tx.popOutput(out) && out.token == 100 && out.bytes == 0 && out.zeroCopySlot == 1);
  CHECK(tx.releaseOutput(out.index, out.token, zcIova1, 1, true) == 0 && b0->queued && b0->iova() == zcIova1 && b0->extSlot == 1);

  CHECK(tx.ledger.accept(200) && tx.ledger.submit(200, 1));
  std::vector<uint32_t> fbd1 = {Raw, 0, zcIova1, 0, 0, b0->size, 0, layout.rawBytes(), 200, 0, 0, 0, 0, 0, 0, 0};
  p.reply({Peer::packet(0x01000009, 0, 2, 5, fbd1), Peer::packet(0x03000162, 0, 2, 1, {1})}, tx.sessionId);
  CHECK(tx.pump() == 0 && tx.popOutput(out) && out.token == 200 && out.bytes == layout.rawBytes() && out.zeroCopySlot == 1);
  CHECK(tx.releaseOutput(out.index, out.token, 0, -1, false) == 0 && !b0->queued && b0->extSlot == -1);
  CHECK(tx.ledger.ebd(1));

  // Per-frame arena fallback does not lock out subsequent frames from zero-copy.
  CHECK(tx.requeueRaw(0, 0, -1) == 0 && b0->queued && b0->iova() == kArenaBase + b0->off && b0->extSlot == -1);
  CHECK(tx.ledger.accept(300) && tx.ledger.submit(300, 0));
  std::vector<uint32_t> fbdArena = {Raw, 0, b0->iova(), 0, 0, b0->size, 0, layout.rawBytes(), 300, 0, 0, 0, 0, 0, 0, 0};
  p.reply({Peer::packet(0x01000009, 0, 2, 5, fbdArena), Peer::packet(0x03000162, 0, 2, 1, {1})}, tx.sessionId);
  CHECK(tx.pump() == 0 && tx.popOutput(out) && out.token == 300 && out.zeroCopySlot == -1);
  CHECK(tx.releaseOutput(out.index, out.token, 0, -1, false) == 0);
  const uint32_t zcIova2 = vsmmu::kZeroCopyBase + ((layout.rawBytes() + 4095u) & ~4095u);
  CHECK(tx.requeueRaw(0, zcIova2, 2) == 0 && b0->queued && b0->iova() == zcIova2 && b0->extSlot == 2);

  CHECK(tx.shutdown() == 0);
}
// A session that goes well writes nothing.
static void quietSessionTest()
{
  Peer p; p.hevc = true; p.hevcPicture = 1; p.firmwareMinimum = 6;
  CHECK(p.hg.configure(caps::CodecId::Hevc, 320, 256, 8));
  Layout layout; CHECK(layout.initCodec(caps::CodecId::Hevc, 320, 256, 8));
  p.expectedInputCap = layout.inputBytes(); p.hg = layout.geo;
  Session tx(p, layout);
  tx.activeWidth = 320; tx.activeHeight = 256; tx.expectedDepth = 8;
  tx.expectedProfile = 0; tx.expectedLevel = 4; tx.expectedTier = 0;
  tx.psc.resolution = 0x01400100; tx.psc.depth = 0x00080008; tx.psc.profile = 0; tx.psc.level = 4; tx.psc.tier = 0; tx.psc.poc = 0;
  tx.initialPsc = tx.psc;
  tx.sessionId = 0x5635beef;
  CHECK(tx.prepareInput() == 0);
  p.hw.clock += 10000000;
  CHECK(tx.pump() == 0 && tx.deadline == UINT64_MAX);
  CHECK(tx.nativeInput(0x5635beef, kAccessUnit, sizeof kAccessUnit, kTimestamp));
  p.hw.log.clear();
  CHECK(tx.transaction() == 0 && tx.pump() == 0 && tx.r.decoded == 1);
  CHECK(tx.shutdown() == 0 && tx.r.closed);
  // The open and close events of a decoder are the VideoToolbox host's and the native interface's, which this test does not build.
  const unsigned lines = unsigned(std::count(p.hw.log.begin(), p.hw.log.end(), '\n'));
  if (lines) std::printf("  a session wrote %u lines; first: %s\n", lines, p.hw.log.substr(0, 90).c_str());
  CHECK(lines == 0);
}
int main()
{
  hevcProtocolTests();
  hevcSPictureAndEmptyRawTests();
  zeroCopySessionRoutingTests();
  routingTests();
  directZeroWarmupTests();
  generalGeometryTests();
  vp9AndAv1SessionTests();
  for (unsigned i = 0; i < 4; ++i)
    negative(i);
  malformed();
  quietSessionTest();
  std::printf("V4 host: %s (scripted firmware, never hardware evidence)\n", failures ? "FAIL" : "PASS");
  return failures ? 1 : 0;
}
