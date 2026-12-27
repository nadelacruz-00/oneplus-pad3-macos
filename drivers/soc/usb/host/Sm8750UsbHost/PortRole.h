// SPDX-License-Identifier: BSD-2-Clause-Patent
// Copyright (c) 2026 Leo Zhang
// Who has the port's USB controller: Sm8750Dwc3's device mode, which stands whenever nothing says otherwise (the debug cable always
// finds it armed), or our host mode while the partner is a peripheral. Portable, no I/O.
#pragma once
#include "Ucsi.h"
#include "../../../power/UsbcWake.h"   // ErhaiPower's USB-C presence word

namespace sm8750usbhost {

// Linux sets the USB role only from a connector status read after a connector change (ucsi.c ucsi_handle_connector_change ->
// ucsi_partner_change) or at UCSI's registration; a command's completion, a failed read and the PPM going away leave the role as it
// is. So a fresh status replaces the committed one, and its absence (a notification pending, the DSP away) leaves it standing.
// The presence word counts the detaches UCSI confirmed: a change ends the connection, also when no pass saw the port empty (plugged
// in again within one status read, or while UCSI was away).
struct PortSession {
  enum class Step : uint8_t { none, start, stop };
  static constexpr uint32_t kDebounceMs = 1000;   // a dock's data-role swap settles first; back to device mode there is no delay

  bool connected = false, peripheral = false;   // the committed status
  bool ended = false;        // this pass: the connection is over, or another one than in the last pass
  bool hosting = false;      // the controller is ours
  bool barred = false;       // a start or a return failed: not again on this connection
  uint64_t due = 0;          // when host mode may start; 0: nobody wants it

  // One pass: the status when it is fresh, the presence word when it is published.
  Step step(const sm8750ucsi::ConnectorStatus *status, const uint32_t *presence, uint64_t now)
  {
    const bool detached = detach(presence);
    if (status) {
      connected = status->connected;
      peripheral = status->peripheral();
    } else if (detached) {
      connected = peripheral = false;
    }
    ended = !connected || detached;
    if (ended) barred = false;
    if (!peripheral || barred) due = 0;
    else if (!due || detached) due = now + kDebounceMs;
    if (hosting) return peripheral && !detached ? Step::none : Step::stop;
    return due && now >= due ? Step::start : Step::none;
  }
  // The device side cannot hand over yet: ask again then.
  void later(uint64_t at) { due = at; }
  void done(Step step, bool ok)
  {
    hosting = step == Step::start && ok;
    barred = !ok && !ended;   // a connection that is over takes its failure with it
    if (barred) due = 0;
  }
  // When the next step comes on its own; 0: never.
  uint64_t deadline() const { return hosting ? 0 : due; }

 private:
  bool counted = false;
  uint32_t detaches = 0;

  bool detach(const uint32_t *presence)
  {
    if (!presence) return false;
    const uint32_t n = erhaipower::UsbcPresence::detaches(*presence);
    const bool changed = counted && n != detaches;
    counted = true;
    detaches = n;
    return changed;
  }
};

}  // namespace sm8750usbhost
