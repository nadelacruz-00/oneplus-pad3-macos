// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host test of Sm8750PmicIrq.h against a model of a PMIC peripheral and the arbiter: the level trigger proves the path once, and no
// key change is lost however its edges fall between the handler's and the thread's steps.
#include "Sm8750PmicIrq.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <initializer_list>

using namespace sm8750pmic;

struct Model {
  uint8_t level, edge = 0x40, high = 0x40, low = 0, enabled = 0, latched = 0;   // bit 6: another interrupt's settings
  uint32_t accEnable = 0, status = 0;
  unsigned messages = 0;
  bool failWrites = false;

  explicit Model(uint8_t now) : level(now) {}
  bool line() const { return accEnable && status; }
  void trigger(uint8_t bits)
  {
    const uint8_t fresh = uint8_t(bits & enabled & ~latched);
    latched |= fresh;
    status |= fresh;
    messages += fresh != 0;
  }
  void settle() { trigger(uint8_t(~edge & ((level & high) | (~level & low)))); }
  void set(uint8_t next)
  {
    const uint8_t rise = uint8_t(next & ~level), fall = uint8_t(level & ~next);
    level = next;
    trigger(uint8_t(edge & ((rise & high) | (fall & low))));
    settle();
  }

  uint32_t arbiter(unsigned, uint32_t offset) { return offset == kIrqStatus ? status : 0; }
  void arbiterWrite(unsigned, uint32_t offset, uint32_t v)
  {
    if (offset == kIrqClear) status &= ~v;
    if (offset == kAccEnable) accEnable = v & 1;
  }
  bool read(unsigned, uint8_t reg, uint8_t *v, unsigned n)
  {
    const uint8_t regs[3] = {edge, high, low};
    assert(reg == kSetType && n == 3);
    memcpy(v, regs, 3);
    return true;
  }
  bool write(unsigned, uint8_t reg, const uint8_t *v, unsigned n)
  {
    if (failWrites) return false;
    for (unsigned i = 0; i < n; ++i) switch (reg + i) {
      case kSetType: edge = v[i]; break;
      case kSetType + 1: high = v[i]; break;
      case kSetType + 2: low = v[i]; break;
      case kLatchedClr: latched &= uint8_t(~v[i]); break;
      case kEnSet: enabled |= v[i]; break;
      case kEnClr: enabled &= uint8_t(~v[i]); break;
      default: assert(false);
      }
    settle();
    return true;
  }
};

static void testLevelProof()
{
  for (uint8_t level : {uint8_t(0), uint8_t(1)}) {
    Model m(level);
    assert(enable(m, 0, 1, [&](Trigger t) { return levelNow(t, 1, level); }));
    assert(m.line() && m.messages == 1);
    assert(take(m, 0) == 1 && !m.line());   // the level stands, but the latch keeps it to one interrupt
    assert(m.edge == 0x40 && (m.high & 0x40));   // the other interrupt's settings are kept
    assert(disable(m, 0, 1) && !m.line() && !m.enabled);
    assert(enable(m, 0, 1, [](Trigger t) { return bothEdges(t, 1); }));
    assert(!m.line() && m.edge == 0x41 && m.high == 0x41 && m.low == 0x01);   // edges: nothing until the key moves
  }
  Model dead(0);
  dead.failWrites = true;
  assert(!enable(dead, 0, 1, [](Trigger t) { return bothEdges(t, 1); }));
}

// Every way to put up to three key changes between the steps of: handler (when the line is up), thread (latch, then level).
static void testNoLostChange()
{
  enum { kSteps = 9 };
  for (unsigned a = 0; a <= kSteps; ++a)
    for (unsigned b = a; b <= kSteps; ++b)
      for (unsigned c = b; c <= kSteps; ++c) {
        Model m(1);
        assert(enable(m, 0, 1, [](Trigger t) { return bothEdges(t, 1); }));
        uint8_t seen = 1;
        bool woken = false;
        const auto change = [&](unsigned step) {
          for (unsigned at : {a, b, c}) if (at == step) m.set(m.level ^ 1);
        };
        unsigned step = 0;
        change(step++);
        for (unsigned round = 0; round < 20; ++round) {
          if (m.line()) woken = take(m, 0) != 0;
          change(step++);
          if (!woken) continue;
          woken = false;
          assert(rearm(m, 0, 1));
          change(step++);
          seen = m.level;
          change(step++);
        }
        assert(step > kSteps && seen == m.level && !m.line());
      }
}

int main()
{
  testLevelProof();
  testNoLostChange();
  puts("pmic irq PASS");
}
