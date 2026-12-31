// SPDX-License-Identifier: BSD-2-Clause-Patent
// Copyright (c) 2026 Leo Zhang.
// User intent shared by the Apple80211 request threads and the radio's one
// worker. A stop survives a quick off/on or disconnect/join until the worker
// finishes the old station's teardown. Only the worker acknowledges stops.
#pragma once
#include <stdint.h>

namespace sm8750wifi {
// Serialized with the profile store. Every accepted SET20 grants exactly one station attempt.
struct WifiJoinRequest {
  // Join/four-way timeout (Sm8750Wifi80211::kAssociateWaitMs + 1.5 s margin) and cold startup budget
  // from Sm8750Wifi.cpp / WifiUserControl.h.
  static constexpr uint64_t kTimeoutMs = 9500;
  static constexpr uint64_t kAcceptTimeoutMs = 22000;
  uint32_t generation = 0;
  uint64_t deadline = 0;
  bool consumed = false;
  bool enterpriseEap = false;
  uint32_t terminal = 2;

  void accept(uint32_t gen, uint64_t now) {
    generation = gen;
    deadline = now + kAcceptTimeoutMs;
    consumed = false;
    enterpriseEap = false;
    terminal = 0;
  }
  void cancel() { enterpriseEap = false; terminal = 2; }
  // The same request again (a wake's restart, a rejoin after the access point ended the association).
  void rearm(uint64_t now) {
    if (!generation) return;
    deadline = now + kAcceptTimeoutMs;
    consumed = false;
    enterpriseEap = false;
    terminal = 0;
  }
  uint32_t result(uint64_t now) const { return (!terminal && !enterpriseEap && now >= deadline) ? 9u : terminal; }
  bool canStart(uint64_t now) const { return !consumed && !result(now); }
  void consume(uint64_t now) { consumed = true; enterpriseEap = false; deadline = now + kTimeoutMs; }
  // Once an enterprise 802.11 association is live, native eapolclient and airportd own EAP and any
  // interactive certificate-trust dialog (canceling via SET 22 on abort/failure, matching stock
  // IO80211Family). Suspend the driver-side join timeout until PMK arrival arms the four-way budget.
  void enterEnterpriseEap(uint32_t gen) {
    if (!consumed || terminal || gen != generation) return;
    enterpriseEap = true;
  }
  // Once eapolclient delivers a PMK, restore the four-way handshake budget.
  void armFourWay(uint32_t gen, uint64_t now) {
    if (!consumed || terminal || gen != generation) return;
    enterpriseEap = false;
    deadline = now + kTimeoutMs;
  }
  bool finish(uint32_t gen, uint32_t status, uint64_t now) {
    if (!gen || gen != generation || terminal) return false;
    terminal = (status == 1u) ? 1u : (!enterpriseEap && now >= deadline ? 9u : status);
    return terminal != 0;
  }
};

struct WifiUserControl {
  enum : uint32_t { kPower = 1, kJoin = 2, kCycle = 4, kSerial = 8 };
  uint32_t word = kPower | kJoin;
  uint32_t applied = 0;

  uint32_t read() const { return __atomic_load_n(&word, __ATOMIC_ACQUIRE); }
  static bool power(uint32_t w) { return (w & kPower) != 0; }
  static uint32_t serial(uint32_t w) { return w >> 3; }
  bool pending(uint32_t w) const { return serial(w) != __atomic_load_n(&applied, __ATOMIC_ACQUIRE); }
  bool allowed(uint32_t w) const { return (w & (kPower | kJoin | kCycle)) == (kPower | kJoin) && !pending(w); }
  bool radioStop() const { const uint32_t w = read(); return !power(w) || (w & kCycle); }
  bool radioOffConfirmed(uint32_t request) const {
    const uint32_t current = read();
    return serial(current) == serial(request) && !(current & kCycle) && !pending(request);
  }

  uint32_t setPower(bool on) {
    uint32_t old = read(), next;
    do {
      // ON can reopen the station gate after a sleep-preparation SET22; an association still needs a fresh request.
      if (power(old) == on && (!on || (old & kJoin))) return old;
      next = on ? (old | kPower | kJoin) : ((old + kSerial) & ~(kPower | kJoin)) | kCycle;
    } while (!__atomic_compare_exchange_n(&word, &old, next, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE));
    return next;
  }
  uint32_t disconnect() {
    uint32_t old = read(), next;
    do {
      if (!(old & kJoin)) return old;
      next = (old + kSerial) & ~kJoin;
    } while (!__atomic_compare_exchange_n(&word, &old, next, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE));
    return next;
  }
  bool join() {
    uint32_t old = read();
    do {
      if (!power(old)) return false;
    } while (!__atomic_compare_exchange_n(&word, &old, old | kJoin, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE));
    return true;
  }
  void stopped(uint32_t w) { __atomic_store_n(&applied, serial(w), __ATOMIC_RELEASE); }
  // Called after WLAN_EN is low and DMA is disabled. A concurrent new off
  // remains pending. ON can change the flags of the same cycle.
  void radioOff(uint32_t w) {
    uint32_t current = read();
    do {
      if (serial(current) != serial(w)) return;
    } while (!__atomic_compare_exchange_n(&word, &current, current & ~kCycle, false,
                                          __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE));
    stopped(w);
  }
};
}
