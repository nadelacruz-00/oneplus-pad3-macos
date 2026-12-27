// SPDX-License-Identifier: BSD-2-Clause-Patent
// PortNotification.h: which messages are the connector's, what every pin assignment gives DisplayPort, and the counters a late pass
// goes by.
#include <array>
#include <cstdio>
#include <cstdlib>
#include "PortNotification.h"

using namespace sm8750usbhost;

#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); std::abort(); } } while (0)

using Wire = std::array<uint8_t, kNotifyBytes>;
static Wire wire(uint8_t mux, uint8_t orientation, uint8_t dp, uint16_t svid = kSvidDp)
{
  Wire w{0x0c, 0x80, 0, 0, 2, 0, 0, 0, 0x16, 0, uint8_t(svid), uint8_t(svid >> 8)};
  w[13] = orientation;
  w[14] = mux;
  w[20] = dp;
  return w;
}
static bool take(PortPins &p, const Wire &w)
{
  PortNotification n;
  CHECK(decodePort(w.data(), uint32_t(w.size()), n));
  return p.take(n);
}

int main()
{
  // The decoder: 32 bytes, the owner, a notification, its opcode, port 0.
  PortNotification n;
  const Wire good = wire(kMuxUsb3Dp, 1, 0xc4);
  CHECK(decodePort(good.data(), 32, n) && n.mux == kMuxUsb3Dp && n.orientation == 1 && n.pin == 4 && n.hpd && n.irq && n.svid == kSvidDp);
  for (uint32_t length : {0u, 11u, 12u, 15u, 31u, 33u}) CHECK(!decodePort(good.data(), length, n));
  for (unsigned at : {0u, 1u, 3u, 4u, 7u, 8u, 12u}) {
    Wire bad = good;
    bad[at] ^= 1;
    CHECK(!decodePort(bad.data(), 32, n));
  }
  CHECK(decodePort(wire(kMuxUsb3, 0, 0xff, 0x8087).data(), 32, n) && !n.pin && !n.hpd && !n.irq);   // another alternate mode's data

  // Every notification the firmware can send: lanes only with the mux the pin assignment goes with, and an orientation.
  for (unsigned mux = 0; mux < 8; ++mux)
    for (unsigned orientation = 0; orientation < 4; ++orientation)
      for (unsigned dp = 0; dp < 256; ++dp)
        for (const uint16_t svid : {kSvidDp, uint16_t(0), uint16_t(0x8087)}) {
          PortPins p;
          CHECK(take(p, wire(uint8_t(mux), uint8_t(orientation), uint8_t(dp), svid)) || (!mux && !(dp & 0x3f)) || svid != kSvidDp);
          const unsigned pin = dp & 0x3f;
          const uint8_t lanes = svid != kSvidDp || orientation > 1 ? 0
                              : mux == kMuxDp4 && (pin == 3 || pin == 5) ? 4 : mux == kMuxUsb3Dp && (pin == 4 || pin == 6) ? 2 : 0;
          const Sm8750PortDisplay d = p.display(true);
          CHECK(d.lanes == lanes && d.hpd == (lanes && (dp & 0x40)) && d.orientation == (lanes ? orientation : 0) && d.awake);
          CHECK(d.irqs == (svid == kSvidDp && mux && (dp & 0x40) && (dp & 0x80)) && !p.display(false).awake);
        }

  // A display plugged, asking for attention, replugged between two passes, gone. Only an interrupt is not a change.
  PortPins p;
  CHECK(take(p, wire(kMuxUsb3Dp, 0, 0x04)) && !p.display(true).hpd && p.display(true).lanes == 2);
  CHECK(take(p, wire(kMuxUsb3Dp, 0, 0x44)) && p.plugs == 1 && p.display(true).hpd);
  CHECK(!take(p, wire(kMuxUsb3Dp, 0, 0x44)) && !take(p, wire(kMuxUsb3Dp, 0, 0xc4)) && p.plugs == 1 && p.irqs == 1);
  CHECK(take(p, wire(kMuxUsb3Dp, 0, 0x04)) && take(p, wire(kMuxUsb3Dp, 0, 0x44)) && p.plugs == 2 && p.irqs == 1);
  CHECK(!take(p, wire(kMuxUsb3Dp, 0, 0xc4)) && p.irqs == 2);
  CHECK(take(p, wire(kMuxNone, 0, 0x40)) && !p.hpd && !p.display(true).lanes);   // the safe state is an HPD-low report
  CHECK(!take(p, wire(kMuxNone, 0, 0xc0)) && p.irqs == 2);
  CHECK(take(p, wire(kMuxNone, 2, 0, 0)) && p.plugs == 2);
  std::puts("usb-host-port-notification: ok");
}
