// SPDX-License-Identifier: BSD-2-Clause-Patent
// What the power-up needs to know of this tablet before its first write: which PMIC peripherals the supplies' regulators are (read
// over the SPMI arbiter's observer channel). Portable (host tests in tests/wifi_host.cpp).
#pragma once
#include <stdint.h>
#include "WifiHw.h"
#include "Sm8750SpmiObserver.h"

namespace sm8750wifi {
using namespace sm8750spmi;

// ---------------------------------------------------------------------------------------------------------------- decoders
inline bool gdscOn(uint32_t gdscr) { return (gdscr & kGdscPwrOn) != 0; }
inline bool branchOff(uint32_t cbcr) { return (cbcr & kCbcrClkOff) != 0; }
inline bool resetAsserted(uint32_t bcr) { return (bcr & kBcrAssert) != 0; }

// The DesignWare LTSSM state (PORT_DEBUG0 bits 5:0); only the states a first link test needs by name.
inline const char *ltssmName(uint32_t state)
{
  switch (state & kLtssmMask) {
  case 0x00: return "detect.quiet";
  case 0x01: return "detect.active";
  case 0x02: return "polling.active";
  case 0x11: return "L0";
  default: return "other";
  }
}

// ------------------------------------------------------------------------------------- the supplies' regulators over SPMI, read only
// The kinds behind the rails, TYPE and SUBTYPE: the PM8550VE's FTSMPS525 and its NLDO515, whose set points are little-endian mV.
constexpr uint8_t kSmpsIdentity[2] = {0x1c, 0x11}, kLdoIdentity[2] = {0x04, 0xad};

// The peripheral behind `apid` is the rail's regulator, and the registers level 2 reads of it answer. The identity decides whose
// registers those are, and while other drivers use the arbiter one read of it can come back "ok" with another register's value:
// two reads in a row have to agree.
inline bool isRegulator(const Io &io, int apid, const Rail &rail)
{
  const uint8_t(&kind)[2] = rail.smps ? kSmpsIdentity : kLdoIdentity;
  uint8_t first[2], second[2], status, regs[7];
  return spmiRead(io, apid, 0x04, first, 2) == ReadResult::ok && spmiRead(io, apid, 0x04, second, 2) == ReadResult::ok &&
         first[0] == second[0] && first[1] == second[1] && first[0] == kind[0] && first[1] == kind[1] &&
         spmiRead(io, apid, 0x08, &status, 1) == ReadResult::ok && spmiRead(io, apid, 0x40, regs, sizeof regs) == ReadResult::ok;
}

// The PPID and the APID of every rail's regulator that is not known yet (PPID 0). Returns how many the arbiter maps that did not
// answer as their rail's kind: worth asking again. A rail the arbiter does not map stays at 0.
inline unsigned findRegulators(const Io &io, uint16_t (&ppid)[kRailCount], int (&apid)[kRailCount])
{
  const Arbiter arbiter = spmiArbiter(io);
  if (!arbiter.v7) return 0;
  unsigned silent = 0;
  for (unsigned i = 0; i < kRailCount; ++i) {
    if (ppid[i]) continue;
    const Rail &rail = kRails[i];
    const uint16_t at = uint16_t(rail.sid << 8 | (rail.smps ? smpsPage(rail.smps) : ldoPage(rail.ldo)));
    const int found = spmiFindApid(io, arbiter, at).apid;
    if (found < 0) continue;
    if (!isRegulator(io, found, rail)) {
      ++silent;
      continue;
    }
    ppid[i] = at;
    apid[i] = found;
  }
  return silent;
}

}  // namespace sm8750wifi
