// SPDX-License-Identifier: BSD-2-Clause-Patent
// The join profile: the network the system asked for and how to join it. SET20 fills it (WifiApple80211.h), the kext keeps it
// until the radio stops, and the supplicant gets the credential over the 802.1X port. No byte of a name, an address or a
// passphrase is ever logged, only lengths and whether they were given.
#pragma once
#include <stdint.h>

#define SM8750_WIFI_PROFILE_MAGIC 0x314a5750u   /* "PWJ1" */
#define SM8750_WIFI_PROFILE_VERSION 1u

enum {
  Sm8750WifiSecOpen = 0,
  Sm8750WifiSecWpa2Psk = 1,
  Sm8750WifiSecSae = 2,
  Sm8750WifiSecWpa2Enterprise = 3,
  Sm8750WifiSecWpa2EnterpriseSha256 = 4,
};
enum { Sm8750WifiProfileBssid = 1u << 0 };

static inline int sm8750_wifi_security_is_enterprise(uint8_t security)
{
  return security == Sm8750WifiSecWpa2Enterprise || security == Sm8750WifiSecWpa2EnterpriseSha256;
}

struct sm8750_wifi_profile {
  uint32_t magic, version, flags;
  uint8_t security;       // Sm8750WifiSec*
  uint8_t ssid_len;       // 1..32
  uint8_t psk_len;        // 0 for an open network; 8..63 for a passphrase, 64 for a key in hex
  uint8_t reserved;
  uint8_t ssid[32];
  uint8_t bssid[6];       // with Sm8750WifiProfileBssid: the access point to prefer
  uint8_t psk[64];
};

// Apple80211 SET 20 uses this kernel boundary to hand a validated, ephemeral
// profile to the level-7 ladder.  It copies the bytes into the driver's locked
// profile store; callers wipe their temporary copy immediately afterwards.
#ifdef __cplusplus
extern "C" {
#endif
int sm8750_wifi_net_menu_join_profile(const struct sm8750_wifi_profile *profile);
#ifdef __cplusplus
}
#endif

static inline int sm8750_wifi_profile_hex(uint8_t c)
{
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

// SAE takes the original password bytes. A 64-digit hex value denotes a raw PSK and is reserved for WPA2.
static inline const char *sm8750_wifi_sae_password_problem(const uint8_t *password, uint32_t length)
{
  if (length < 8 || length > 64) return "an SAE password outside 8 to 64 bytes";
  int all_hex = 1;
  for (uint32_t i = 0; i < length; ++i) {
    if (password[i] < 0x20 || password[i] == 0x7f) return "an SAE password with a control byte";
    all_hex &= sm8750_wifi_profile_hex(password[i]) >= 0;
  }
  if (length == 64 && all_hex) return "a raw PSK supplied for SAE";
  return 0;
}

// What is wrong with a profile, or 0.
static inline const char *sm8750_wifi_profile_problem(const struct sm8750_wifi_profile *p, uint32_t size)
{
  uint32_t i;
  if (!p || size != sizeof *p) return "a profile of the wrong size";
  if (p->magic != SM8750_WIFI_PROFILE_MAGIC || p->version != SM8750_WIFI_PROFILE_VERSION) return "an unknown profile version";
  if (p->ssid_len < 1 || p->ssid_len > 32) return "a network name that is not 1 to 32 bytes";
  if (p->security == Sm8750WifiSecOpen) {
    if (p->psk_len) return "a passphrase for an open network";
  } else if (sm8750_wifi_security_is_enterprise(p->security)) {
    if (p->psk_len) return "a passphrase for an enterprise network";
  } else if (p->security == Sm8750WifiSecSae) {
    const char *problem = sm8750_wifi_sae_password_problem(p->psk, p->psk_len);
    if (problem) return problem;
  } else if (p->security == Sm8750WifiSecWpa2Psk) {
    if (p->psk_len == 64) {
      for (i = 0; i < 64; ++i) {
        const uint8_t c = p->psk[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return "a 64-character key that is not hex";
      }
    } else {
      if (p->psk_len < 8 || p->psk_len > 63) return "a passphrase that is not 8 to 63 characters";
      for (i = 0; i < p->psk_len; ++i)
        if (p->psk[i] < 0x20 || p->psk[i] > 0x7e) return "a passphrase with a character that is not printable ASCII";
    }
  } else {
    return "an unknown security kind";
  }
  if (p->flags & ~(uint32_t)Sm8750WifiProfileBssid) return "unknown profile flags";
  if (p->flags & Sm8750WifiProfileBssid) {
    uint32_t zero = 1;
    for (i = 0; i < 6; ++i) zero = zero && !p->bssid[i];
    if (zero || (p->bssid[0] & 1)) return "an access point address that is zero or a group address";
  }
  return 0;
}

static inline const char *sm8750_wifi_security_name(uint8_t security)
{
  return security == Sm8750WifiSecOpen ? "open"
         : security == Sm8750WifiSecWpa2Psk ? "WPA2-PSK"
         : security == Sm8750WifiSecSae ? "WPA3-SAE"
         : security == Sm8750WifiSecWpa2Enterprise ? "WPA2-Enterprise"
         : security == Sm8750WifiSecWpa2EnterpriseSha256 ? "WPA2-Enterprise-SHA256"
                                                         : "unknown";
}

// Wipes a profile so that the compiler cannot drop the stores (the caller's copy and the kernel's when the radio stops).
static inline void sm8750_wifi_profile_wipe(struct sm8750_wifi_profile *p)
{
  volatile uint8_t *at = (volatile uint8_t *)p;
  uint32_t i;
  if (!p) return;
  for (i = 0; i < sizeof *p; ++i) at[i] = 0;
}
