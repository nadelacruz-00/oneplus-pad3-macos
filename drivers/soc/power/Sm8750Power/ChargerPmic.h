// SPDX-License-Identifier: BSD-2-Clause-Patent
// piano's charger PMIC (PMIH010x, SID 7) as the application processor sees it: read only, through SpmiObserver.h. The buck charger is
// driven by the audio DSP's firmware (docs/drivers/charging.md); this side can only look. Facts (Project-SunUEFI Sm8750UsbTypec.c,
// BSD-2-Clause-Patent, from the stock PmicDxe; UPSTREAM):
//   REVID 0x100: TYPE (+4) 0x51, SUBTYPE (+5) the PMIC model, 0x47 or 0x56 on piano;
//   the charger block is the lowest SID 7 peripheral of TYPE 0x02 with SUBTYPE 0x7f, 0xa8 or 0xba; the other blocks are offsets from
//   it, each moved by 0x300 for SUBTYPE 0xba..0xc4: DCDC +0x100, USBIN +0x300, Type-C +0x600.
#ifndef SM8750_POWER_CHARGER_PMIC_H
#define SM8750_POWER_CHARGER_PMIC_H
#include <stdint.h>
#include "Sm8750SpmiObserver.h"

namespace sm8750power {
using namespace sm8750spmi;

constexpr uint8_t kChargerSid = 7;
constexpr uint16_t kRevid = 0x100;

struct Block {
  uint16_t address = 0;  // peripheral base (SID-relative)
  int apid = -1;
  uint32_t owner = 0;    // the APID's owner EE (0 = this processor)
};

struct ChargerLayout {
  bool found = false;
  uint8_t revType = 0, model = 0, subtype = 0;
  Block charger, dcdc, usbin, typec;
  // The survey of SID 7: peripherals in the map, and how many each EE owns.
  uint32_t peripherals = 0, ownedBy[8] = {};
  const char *why = "";   // why found is false
};

inline bool chargerSubtype(uint8_t subtype) { return subtype == 0x7f || subtype == 0xa8 || subtype == 0xba; }
inline uint16_t chargerShift(uint8_t subtype) { return subtype >= 0xba && subtype <= 0xc4 ? 0x300 : 0; }

inline Block findBlock(const Io &io, const Arbiter &a, uint16_t address)
{
  Block b;
  b.address = address;
  const Apid found = spmiFindApid(io, a, uint16_t(kChargerSid << 8 | address >> 8));
  b.apid = found.apid;
  b.owner = found.owner;
  return b;
}

// Finds the blocks; reads only peripheral TYPE/SUBTYPE registers and the arbiter's tables.
inline ChargerLayout discoverCharger(const Io &io, const Arbiter &a)
{
  ChargerLayout l;
  for (uint32_t i = 0; i < a.count; ++i) {
    const uint32_t map = spmiMap(io, i);
    if (!map || (spmiPpid(map) >> 8) != kChargerSid) continue;
    l.peripherals++;
    l.ownedBy[spmiOwner(io, i)]++;
  }
  uint8_t id[2] = {};
  const Block revid = findBlock(io, a, kRevid);
  if (revid.apid < 0 || spmiRead(io, revid.apid, 4, id, 2) != ReadResult::ok) {
    l.why = "no REVID on SID 7";
    return l;
  }
  l.revType = id[0];
  l.model = id[1];
  if (id[0] != 0x51 || (id[1] != 0x47 && id[1] != 0x56)) {
    l.why = "not a PMIH010x (REVID type/model)";
    return l;
  }
  // The lowest charger-type peripheral.
  bool have = false;
  uint16_t best = 0;
  for (uint32_t i = 0; i < a.count; ++i) {
    const uint32_t map = spmiMap(io, i);
    const uint16_t ppid = spmiPpid(map);
    if (!map || (ppid >> 8) != kChargerSid) continue;
    const uint16_t address = uint16_t((ppid & 0xff) << 8);
    if (have && address >= best) continue;
    uint8_t kind[2] = {};
    if (spmiRead(io, int(i), 4, kind, 2) != ReadResult::ok || kind[0] != 0x02 || !chargerSubtype(kind[1])) continue;
    best = address;
    l.subtype = kind[1];
    have = true;
  }
  if (!have) {
    l.why = "no charger block (TYPE 0x02)";
    return l;
  }
  const uint16_t shift = chargerShift(l.subtype);
  l.charger = findBlock(io, a, best);
  l.dcdc = findBlock(io, a, uint16_t(best + shift + 0x100));
  l.usbin = findBlock(io, a, uint16_t(best + shift + 0x300));
  l.typec = findBlock(io, a, uint16_t(best + shift + 0x600));
  if (l.typec.apid < 0) {
    l.why = "no Type-C block at charger + 0x600";
    return l;
  }
  l.found = true;
  l.why = "";
  return l;
}

}  // namespace sm8750power
#endif
