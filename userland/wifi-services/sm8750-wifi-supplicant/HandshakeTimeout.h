// SPDX-License-Identifier: BSD-2-Clause-Patent
// How long sm8750-wifi-supplicant may sleep in poll(2) on the 802.1X port.
#ifndef SM8750_WIFI_HANDSHAKE_TIMEOUT_H
#define SM8750_WIFI_HANDSHAKE_TIMEOUT_H

#include <stdint.h>

// wpa_supplicant's wait for the first EAPOL frame of an association.
enum { SM8750_WIFI_M1_TIMEOUT_MS = 10000 };

// -1 (for ever) unless message 1 is awaited (`hs_state` 0) since `since_ms` (0: not awaited); 0 when its time is up.
static inline int supplicant_m1_wait_ms(int hs_state, uint64_t since_ms, uint64_t now_ms)
{
  if (hs_state != 0 || since_ms == 0) return -1;
  const uint64_t waited = now_ms - since_ms;
  return waited >= SM8750_WIFI_M1_TIMEOUT_MS ? 0 : (int)(SM8750_WIFI_M1_TIMEOUT_MS - waited);
}

#endif  // SM8750_WIFI_HANDSHAKE_TIMEOUT_H
