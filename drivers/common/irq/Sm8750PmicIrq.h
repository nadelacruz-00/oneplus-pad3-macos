// SPDX-License-Identifier: BSD-2-Clause-Patent
// PMIC peripherals' interrupts through SM8750's SPMI arbiter v7 (sm8750.dtsi spmi@c400000; behaviour: Linux
// drivers/spmi/spmi-pmic-arb.c). A peripheral latches a trigger and tells the arbiter once; the arbiter holds its line (PDC pin 1,
// INTID 778) until IRQ_CLEAR, and the peripheral says nothing more until LATCHED_CLR. So the handler clears the arbiter, and the
// thread clears the latch before it reads the level: a change after that read is a new interrupt.
// Portable over Bus (tests/pmic_irq.cpp):
//   uint32_t arbiter(unsigned i, uint32_t offset)  void arbiterWrite(unsigned i, uint32_t offset, uint32_t value)   any context
//   bool read(unsigned i, uint8_t reg, uint8_t *v, unsigned n)  bool write(unsigned i, uint8_t reg, const uint8_t *v, unsigned n)
// i: the peripheral, by its place in the owner's list.
#pragma once
#include <stdint.h>

namespace sm8750pmic {
namespace {

constexpr uint64_t kChannels = 0x0c500000;   // "chnls": 0x1000 per APID, for the execution environment that owns it
constexpr uint32_t kChannelBytes = 0x1000;
constexpr uint32_t kAccEnable = 0x100, kIrqStatus = 0x104, kIrqClear = 0x108;             // pmic_arb_*_v7
constexpr uint8_t kSetType = 0x11, kLatchedClr = 0x14, kEnSet = 0x15, kEnClr = 0x16;      // enum qpnpint_regs

struct Trigger {
  uint8_t edge, high, low;   // SET_TYPE, POLARITY_HIGH, POLARITY_LOW
};
constexpr Trigger bothEdges(Trigger found, uint8_t bits)
{
  return {uint8_t(found.edge | bits), uint8_t(found.high | bits), uint8_t(found.low | bits)};
}
// The level the pins have now: the peripheral triggers as soon as it is enabled.
constexpr Trigger levelNow(Trigger found, uint8_t bits, uint8_t level)
{
  return {uint8_t(found.edge & ~bits), uint8_t((found.high & ~bits) | (level & bits)), uint8_t((found.low & ~bits) | (~level & bits))};
}

template <class Bus> bool disable(Bus &bus, unsigned i, uint8_t bits)
{
  const bool ok = bus.write(i, kEnClr, &bits, 1) && bus.write(i, kLatchedClr, &bits, 1);
  bus.arbiterWrite(i, kIrqClear, bits);
  return ok;
}

template <class Bus, class Select> bool enable(Bus &bus, unsigned i, uint8_t bits, Select &&select)
{
  uint8_t found[3];
  if (!disable(bus, i, bits) || !bus.read(i, kSetType, found, 3)) return false;
  const Trigger t = select(Trigger{found[0], found[1], found[2]});
  const uint8_t type[3] = {t.edge, t.high, t.low}, on[2] = {bits, bits};   // LATCHED_CLR, EN_SET
  if (!bus.write(i, kSetType, type, 3)) return false;
  bus.arbiterWrite(i, kAccEnable, 1);
  return bus.write(i, kLatchedClr, on, 2);
}

// The handler's part: what the peripheral triggered, the arbiter's line released.
template <class Bus> uint32_t take(Bus &bus, unsigned i)
{
  const uint32_t status = bus.arbiter(i, kIrqStatus);
  if (status) bus.arbiterWrite(i, kIrqClear, status);
  return status;
}

// The thread's part, before it reads the level.
template <class Bus> bool rearm(Bus &bus, unsigned i, uint8_t bits) { return bus.write(i, kLatchedClr, &bits, 1); }

}  // namespace
}  // namespace sm8750pmic
