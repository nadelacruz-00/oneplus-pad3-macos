// SPDX-License-Identifier: BSD-2-Clause-Patent
// The UCSI connector status, as ErhaiPower hands it on (Sm8750UsbcContract.h). Portable, no I/O. The UCSI specification (Intel, 1.2),
// GET_CONNECTOR_STATUS.
#pragma once
#include <stdint.h>

namespace sm8750ucsi {

// ----------------------------------------------------------------------------------------------- GET_CONNECTOR_STATUS
// Bits 15:0 the changes since the last acknowledgement, 18:16 the power operation mode, 19 connected, 20 power direction (1: we are
// the provider: we source VBUS), 28:21 the partner flags (21 USB, 22 alternate mode), 31:29 the partner type, 63:32 the request data
// object.
enum PowerMode : uint8_t { kModeNone = 0, kModeDefault = 1, kModeBc = 2, kModePd = 3, kModeTypec1_5 = 4, kModeTypec3_0 = 5 };
enum PartnerType : uint8_t { kPartnerNone = 0, kPartnerDfp = 1, kPartnerUfp = 2, kPartnerCable = 3, kPartnerCableUfp = 4,
                             kPartnerDebug = 5, kPartnerAudio = 6 };
constexpr uint8_t kPartnerFlagUsb = 1u << 0, kPartnerFlagAltMode = 1u << 1;
struct ConnectorStatus {
  uint8_t powerMode = 0, partnerFlags = 0, partnerType = 0;
  bool connected = false, provider = false;

  // The partner is a peripheral, a hub or a dock's data side: the data role comes from its type alone. Which way VBUS flows does not
  // matter, a dock with its own supply charges the tablet.
  bool peripheral() const { return connected && (partnerType == kPartnerUfp || partnerType == kPartnerCableUfp); }
};
// A bit field of the little-endian structure in m (bytes long).
inline uint32_t bits(const uint8_t *m, unsigned bytes, unsigned offset, unsigned size)
{
  uint32_t v = 0;
  for (unsigned i = 0; i < size; ++i) {
    const unsigned b = offset + i;
    if (b / 8 < bytes && (m[b / 8] >> (b % 8)) & 1u) v |= 1u << i;
  }
  return v;
}
inline ConnectorStatus decodeStatus(const uint8_t *m, unsigned bytes)
{
  ConnectorStatus s;
  s.powerMode = uint8_t(bits(m, bytes, 16, 3));
  s.connected = bits(m, bytes, 19, 1) != 0;
  s.provider = bits(m, bytes, 20, 1) != 0;
  s.partnerFlags = uint8_t(bits(m, bytes, 21, 8));
  s.partnerType = uint8_t(bits(m, bytes, 29, 3));
  return s;
}
inline const char *partnerTypeName(uint8_t t)
{
  switch (t) {
    case kPartnerDfp: return "DFP";
    case kPartnerUfp: return "UFP";
    case kPartnerCable: return "powered cable";
    case kPartnerCableUfp: return "powered cable + UFP";
    case kPartnerDebug: return "debug accessory";
    case kPartnerAudio: return "audio accessory";
    default: return "none";
  }
}
inline const char *powerModeName(uint8_t m)
{
  switch (m) {
    case kModeDefault: return "USB default";
    case kModeBc: return "BC 1.2";
    case kModePd: return "PD";
    case kModeTypec1_5: return "Type-C 1.5 A";
    case kModeTypec3_0: return "Type-C 3.0 A";
    default: return "none";
  }
}

}  // namespace sm8750ucsi
