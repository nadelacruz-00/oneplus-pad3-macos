// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host test of what the power-up asks before its first write (WifiSurvey.h): the PCIe NoC's vote, and the
// supplies' regulators over an SPMI arbiter model, with no store other than the observer channel's read commands.
#include "WifiSurvey.h"
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <vector>

using namespace sm8750wifi;
static int failures;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)

static void testNocVote()
{
  // The vote: Gen2 x2 (1 000 000 kB/s) over a bus 8 bytes wide, aux width 16, unit 1000: 2 000 000 x 1000 / 1000, clamped.
  CHECK(pcieLaneKbps(1) == 250000 && pcieLaneKbps(2) == 500000 && pcieLaneKbps(3) == 984500);
  CHECK(bcmVote(2 * pcieLaneKbps(2), 1000, 16, kNocBusWidth) == kBcmVoteMask);
  CHECK(bcmVote(2 * pcieLaneKbps(2), 2000000, 4, kNocBusWidth) == 250);   // 500 000 x 1000 / 2 000 000
  CHECK(bcmVote(1, 0xffffffffu, 1, kNocBusWidth) == 1);                     // a small vote is never lost
  CHECK(bcmVote(0, 1000, 16, kNocBusWidth) == 0 && bcmVote(1000, 0, 16, kNocBusWidth) == 0);
  CHECK(bcmCommand(0, 250) == (kBcmCommit | kBcmValid | 250u));
  CHECK(bcmCommand(0, 0) == kBcmCommit);                                     // the vote withdrawn: commit, not valid
  CHECK(bcmCommand(0x5000, 0x5000) == (kBcmCommit | kBcmValid | kBcmVoteMask << kBcmVoteXShift | kBcmVoteMask));
  CHECK(!(bcmCommand(kBcmVoteMask, kBcmVoteMask) & 0x90000000u));            // bits 31 and 28 clear (Sm8750Gpu's BCM rule)
}

// ------------------------------------------------------------------------------------------------------- the SPMI arbiter model
struct Arb {
  std::map<uint32_t, uint32_t> core, cnfg, obsv;
  std::map<uint32_t, uint8_t> regs;   // PPID << 8 | register
  std::map<uint32_t, uint32_t> apidPpid;
  std::map<uint32_t, std::pair<unsigned, uint8_t>> glitch;   // PPID -> (TYPE reads left that answer "ok" with this value)
  std::set<uint32_t> failing;                                // PPIDs whose set point does not read
  unsigned commands = 0, otherWrites = 0, next = 10;
  Arb()
  {
    core[0] = 0x70010000;
    core[4] = 500;
  }
  void place(uint32_t ppid, uint8_t type, uint8_t subtype)
  {
    const uint32_t apid = next++;
    core[kSpmiApidMap + 4 * apid] = 1u << 31 | ppid << 8;
    cnfg[4 * apid] = 0;
    apidPpid[apid] = ppid;
    regs[ppid << 8 | 0x04] = type;
    regs[ppid << 8 | 0x05] = subtype;
  }
  static uint32_t rd(void *c, Window w, uint32_t o)
  {
    Arb &a = *static_cast<Arb *>(c);
    return (w == Window::core ? a.core : w == Window::cnfg ? a.cnfg : a.obsv)[o];
  }
  static void wr(void *c, Window w, uint32_t o, uint32_t v)
  {
    Arb &a = *static_cast<Arb *>(c);
    if (w != Window::obsv || o % kObsvStride != kObsvCmd) { ++a.otherWrites; return; }
    ++a.commands;
    const uint32_t apid = o / kObsvStride, opcode = v >> 27, reg = (v >> 4) & 0xff, count = (v & 7) + 1;
    CHECK(opcode == kOpExtReadL);
    uint32_t lo = 0, hi = 0;
    for (uint32_t b = 0; b < count; ++b) {
      uint32_t byte = a.regs[a.apidPpid[apid] << 8 | (reg + b)];
      auto g = a.glitch.find(a.apidPpid[apid]);
      if (reg + b == 0x04 && g != a.glitch.end() && g->second.first) {
        --g->second.first;
        byte = g->second.second;
      }
      (b < 4 ? lo : hi) |= byte << (8 * (b & 3));
    }
    a.obsv[o + kObsvStatus] = kStatusDone | (reg == 0x40 && a.failing.count(a.apidPpid[apid]) ? kStatusErrors : 0u);
    a.obsv[o + kObsvData0] = lo;
    a.obsv[o + kObsvData1] = hi;
  }
  static void delay(void *, unsigned) {}
  Io io() { return {this, rd, wr, delay}; }
};

static uint16_t ppidOf(const Rail &r) { return uint16_t(r.sid << 8 | (r.smps ? smpsPage(r.smps) : ldoPage(r.ldo))); }
static void placeRails(Arb &m, unsigned except = kRailCount)
{
  for (unsigned i = 0; i < kRailCount; ++i)
    if (i != except) m.place(ppidOf(kRails[i]), kRails[i].smps ? 0x1c : 0x04, kRails[i].smps ? 0x11 : 0xad);
}
struct Found {
  uint16_t ppid[kRailCount] = {};
  int apid[kRailCount] = {};
  unsigned count() const
  {
    unsigned n = 0;
    for (uint16_t p : ppid) n += p != 0;
    return n;
  }
};

static void testRegulators()
{
  Arb m;
  placeRails(m);
  Found f;
  CHECK(findRegulators(m.io(), f.ppid, f.apid) == 0 && f.count() == kRailCount);
  for (unsigned i = 0; i < kRailCount; ++i) CHECK(f.ppid[i] == ppidOf(kRails[i]) && m.apidPpid[uint32_t(f.apid[i])] == f.ppid[i]);
  CHECK(m.otherWrites == 0 && m.commands > 0);   // the only stores are observer read commands
  const unsigned before = m.commands;
  CHECK(findRegulators(m.io(), f.ppid, f.apid) == 0 && m.commands == before);   // what is known is not asked again

  Arb absent;   // a rail the arbiter does not map: not found, and nothing to ask again
  placeRails(absent, 1);
  Found g;
  CHECK(findRegulators(absent.io(), g.ppid, g.apid) == 0 && g.count() == kRailCount - 1 && !g.ppid[1]);

  Arb old;   // an arbiter of another version: no command
  placeRails(old);
  old.core[0] = 0x50000000;
  Found h;
  CHECK(findRegulators(old.io(), h.ppid, h.apid) == 0 && h.count() == 0 && old.commands == 0);
}

// A regulator that does not answer as its kind is left out and counted, and found once it does.
static void testRegulatorsAskedAgain()
{
  const uint16_t first = ppidOf(kRails[0]), last = ppidOf(kRails[kRailCount - 1]);
  Arb m;
  placeRails(m);
  m.glitch[first] = {1, 0x00};   // one identity read "ok" with another register's value
  m.failing.insert(last);
  Found f;
  CHECK(findRegulators(m.io(), f.ppid, f.apid) == 2 && f.count() == kRailCount - 2 && !f.ppid[0] && !f.ppid[kRailCount - 1]);
  CHECK(findRegulators(m.io(), f.ppid, f.apid) == 1 && f.ppid[0] == first && !f.ppid[kRailCount - 1]);
  m.failing.clear();
  CHECK(findRegulators(m.io(), f.ppid, f.apid) == 0 && f.count() == kRailCount);

  Arb other;   // twice the same answer, of another kind
  placeRails(other, 0);
  other.place(first, 0x09, 0x00);
  Found g;
  CHECK(findRegulators(other.io(), g.ppid, g.apid) == 1 && !g.ppid[0]);
}

int main()
{
  testNocVote();
  testRegulators();
  testRegulatorsAskedAgain();
  if (failures) {
    std::printf("wifi_host: %d failures\n", failures);
    return 1;
  }
  std::printf("wifi_host: all passed\n");
  return 0;
}
