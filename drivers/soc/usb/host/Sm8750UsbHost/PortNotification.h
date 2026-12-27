// Origin: https://github.com/lenzhang/UniXNU-xiaomipad8pro, 751a0a12a6169c1af1d1d9f3e2b7ae2a8bd004cb
// SPDX-License-Identifier: BSD-2-Clause-Patent
// The DSP's USB-C port notification (PMIC GLINK owner 0x800c, opcode 0x16) and what the connector's pins carry by it. Portable, no I/O.
// struct usbc_notify, as Linux drivers/soc/qcom/pmic_glink_altmode.c reads it (exactly 32 bytes): the GLINK header with the SVID in
// the opcode's bits 31:16, the port @12, the orientation @13 (0 normal, 1 reverse, else none), the mux state @14 and, for DisplayPort,
// @20 the pin assignment (5:0, 1 A .. 6 F), HPD (6) and IRQ_HPD (7).
#pragma once
#include <stdint.h>
#include <Sm8750UsbcPort.h>

namespace sm8750usbhost {

enum Mux : uint8_t { kMuxNone = 0, kMuxUsb3 = 1, kMuxDp4 = 2, kMuxUsb3Dp = 3, kMuxTunnel = 4 };
constexpr uint32_t kNotifyBytes = 32;
constexpr uint16_t kSvidDp = 0xff01;

struct PortNotification {
  uint8_t orientation = 0xff, mux = kMuxNone, pin = 0;   // pin, hpd, irq: DisplayPort's
  uint16_t svid = 0;
  bool hpd = false, irq = false;
};
// Whether it is one, of the tablet's connector (port 0).
inline bool decodePort(const uint8_t *d, uint32_t length, PortNotification &n)
{
  const auto word = [d](unsigned at) { return uint32_t(d[at]) | uint32_t(d[at + 1]) << 8 | uint32_t(d[at + 2]) << 16 | uint32_t(d[at + 3]) << 24; };
  if (length != kNotifyBytes || word(0) != 0x800c || word(4) != 2 || (word(8) & 0xff) != 0x16 || d[12]) return false;
  n = {};
  n.orientation = d[13];
  n.mux = d[14];
  n.svid = uint16_t(word(8) >> 16);
  if (n.svid == kSvidDp) {
    n.pin = d[20] & 0x3f;
    n.hpd = d[20] & 0x40;
    n.irq = d[20] & 0x80;
  }
  return true;
}

// The connector's pins, by the notifications so far. Counted, so that a pass that comes late misses no replug and no interrupt.
struct PortPins {
  PortNotification now;     // the last one
  bool hpd = false;         // a display behind the pins
  uint32_t plugs = 0, irqs = 0;

  // Whether more than an interrupt came.
  bool take(const PortNotification &n)
  {
    const bool high = n.mux != kMuxNone && n.hpd;   // DisplayPort without a connection is the safe state
    const bool changed = high != hpd || n.mux != now.mux || n.orientation != now.orientation || n.svid != now.svid || n.pin != now.pin;
    plugs += high && !hpd;
    irqs += high && n.irq;
    hpd = high;
    now = n;
    return changed;
  }

  // C and E give DisplayPort all four lanes, D and F two of them beside USB 3; Linux's switch driver (fsa4480_set) refuses A and B.
  uint8_t displayLanes() const
  {
    if (now.orientation > 1) return 0;
    if (now.mux == kMuxDp4 && (now.pin == 3 || now.pin == 5)) return 4;
    if (now.mux == kMuxUsb3Dp && (now.pin == 4 || now.pin == 6)) return 2;
    return 0;
  }
  Sm8750PortDisplay display(bool awake) const
  {
    const uint8_t lanes = displayLanes();
    return {.lanes = lanes, .orientation = uint8_t(lanes ? now.orientation : 0), .hpd = lanes && hpd, .awake = awake, .plugs = plugs, .irqs = irqs};
  }
};

inline const char *muxName(uint8_t mux)
{
  switch (mux) {
    case kMuxNone: return "no connection";
    case kMuxUsb3: return "USB 3";
    case kMuxDp4: return "DisplayPort on 4 lanes";
    case kMuxUsb3Dp: return "USB 3 and DisplayPort on 2 lanes";
    case kMuxTunnel: return "tunnelling";
    default: return "unknown";
  }
}

}  // namespace sm8750usbhost
