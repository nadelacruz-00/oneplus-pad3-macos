// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host test of the join profile's rules (WifiProfile.h): what a usable profile is, and that a wipe leaves nothing behind. The
// profiles here are made up for the test.
//   c++ -std=c++20 -Wall -Wextra -Werror -I.. profile_host.cpp -o /tmp/profile_host && /tmp/profile_host
#include "WifiProfile.h"
#include <cstdio>
#include <cstring>

static int failures;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)

static sm8750_wifi_profile base(uint8_t security)
{
  sm8750_wifi_profile p;
  std::memset(&p, 0, sizeof p);
  p.magic = SM8750_WIFI_PROFILE_MAGIC;
  p.version = SM8750_WIFI_PROFILE_VERSION;
  p.security = security;
  std::memcpy(p.ssid, "test-network", 12);
  p.ssid_len = 12;
  if (security == Sm8750WifiSecWpa2Psk || security == Sm8750WifiSecSae) {
    std::memcpy(p.psk, "correct horse", 13);
    p.psk_len = 13;
  }
  return p;
}

int main()
{
  sm8750_wifi_profile p = base(Sm8750WifiSecWpa2Psk);
  CHECK(!sm8750_wifi_profile_problem(&p, sizeof p));
  p = base(Sm8750WifiSecOpen);
  CHECK(!sm8750_wifi_profile_problem(&p, sizeof p));
  // the structure itself
  CHECK(sm8750_wifi_profile_problem(nullptr, sizeof p));
  CHECK(sm8750_wifi_profile_problem(&p, sizeof p - 1));
  p.magic = 0;
  CHECK(sm8750_wifi_profile_problem(&p, sizeof p));
  p = base(Sm8750WifiSecOpen);
  p.version = 2;
  CHECK(sm8750_wifi_profile_problem(&p, sizeof p));
  // the name
  p = base(Sm8750WifiSecOpen);
  p.ssid_len = 0;
  CHECK(sm8750_wifi_profile_problem(&p, sizeof p));
  p.ssid_len = 33;
  CHECK(sm8750_wifi_profile_problem(&p, sizeof p));
  p.ssid_len = 32;
  CHECK(!sm8750_wifi_profile_problem(&p, sizeof p));
  // the passphrase: none for an open network; 8 to 63 printable, or 64 hex, for WPA2-PSK
  p = base(Sm8750WifiSecOpen);
  p.psk_len = 8;
  CHECK(sm8750_wifi_profile_problem(&p, sizeof p));
  p = base(Sm8750WifiSecWpa2Psk);
  p.psk_len = 7;
  CHECK(sm8750_wifi_profile_problem(&p, sizeof p));
  p.psk_len = 0;
  CHECK(sm8750_wifi_profile_problem(&p, sizeof p));
  std::memset(p.psk, 'a', 63);
  p.psk_len = 63;
  CHECK(!sm8750_wifi_profile_problem(&p, sizeof p));
  p.psk[10] = 0x07;
  CHECK(sm8750_wifi_profile_problem(&p, sizeof p));
  std::memset(p.psk, 'F', 64);
  p.psk_len = 64;
  CHECK(!sm8750_wifi_profile_problem(&p, sizeof p));
  p.psk[63] = 'g';
  CHECK(sm8750_wifi_profile_problem(&p, sizeof p));
  p = base(7);
  CHECK(sm8750_wifi_profile_problem(&p, sizeof p));
  // the addresses
  p = base(Sm8750WifiSecOpen);
  p.flags = Sm8750WifiProfileBssid;
  CHECK(sm8750_wifi_profile_problem(&p, sizeof p));   // all zeros
  p.bssid[0] = 0x01;
  CHECK(sm8750_wifi_profile_problem(&p, sizeof p));   // a group address
  p.bssid[0] = 0x02;
  CHECK(!sm8750_wifi_profile_problem(&p, sizeof p));
  p.flags |= 1u << 5;
  CHECK(sm8750_wifi_profile_problem(&p, sizeof p));
  // the wipe
  p = base(Sm8750WifiSecWpa2Psk);
  sm8750_wifi_profile_wipe(&p);
  const uint8_t *bytes = reinterpret_cast<const uint8_t *>(&p);
  bool clean = true;
  for (unsigned i = 0; i < sizeof p; ++i) clean = clean && !bytes[i];
  CHECK(clean);
  CHECK(std::strcmp(sm8750_wifi_security_name(Sm8750WifiSecWpa2Psk), "WPA2-PSK") == 0);
  CHECK(std::strcmp(sm8750_wifi_security_name(Sm8750WifiSecSae), "WPA3-SAE") == 0);
  CHECK(std::strcmp(sm8750_wifi_security_name(Sm8750WifiSecWpa2Enterprise), "WPA2-Enterprise") == 0);
  CHECK(std::strcmp(sm8750_wifi_security_name(Sm8750WifiSecWpa2EnterpriseSha256), "WPA2-Enterprise-SHA256") == 0);
  CHECK(sm8750_wifi_security_is_enterprise(Sm8750WifiSecWpa2Enterprise));
  CHECK(sm8750_wifi_security_is_enterprise(Sm8750WifiSecWpa2EnterpriseSha256));
  CHECK(!sm8750_wifi_security_is_enterprise(Sm8750WifiSecWpa2Psk));
  // Enterprise profiles carry no PSK (macOS eapolclient supplies MSK after association)
  const uint8_t entSecs[] = {Sm8750WifiSecWpa2Enterprise, Sm8750WifiSecWpa2EnterpriseSha256};
  for (uint8_t sec : entSecs) {
    p = base(sec);
    CHECK(!sm8750_wifi_profile_problem(&p, sizeof p));
    p.psk_len = 8;
    std::memset(p.psk, 'a', 8);
    CHECK(sm8750_wifi_profile_problem(&p, sizeof p) != nullptr);
  }
  // WPA3-SAE: 8..64 non-control bytes; 64-hex raw PSK reserved for WPA2
  p = base(Sm8750WifiSecSae);
  CHECK(!sm8750_wifi_profile_problem(&p, sizeof p));
  std::memset(p.psk, 'z', 64);
  p.psk_len = 64;
  CHECK(!sm8750_wifi_profile_problem(&p, sizeof p));
  std::memset(p.psk, 'A', 64);
  CHECK(sm8750_wifi_profile_problem(&p, sizeof p) != nullptr);
  p.psk[0] = 0x1f;
  p.psk_len = 12;
  CHECK(sm8750_wifi_profile_problem(&p, sizeof p) != nullptr);
  std::printf(failures ? "profile_host: %d check(s) failed\n" : "profile_host: all passed\n", failures);
  return failures ? 1 : 0;
}
