// SPDX-License-Identifier: BSD-2-Clause-Patent
// Copyright (c) 2026, Leo Zhang. All rights reserved.
// Origin: lenzhang/UniXNU-xiaomipad8pro@ba3f4c833e93e47a319d8a6668f6b2baf06d4311 (package/PianoTouch/TouchScreenHid.h)
// Adapted for OnePlus Pad 2 Pro (erhai): board-generated physical panel dimensions from boards/erhai/board.toml.
//
// Standard HID 1.11 multi-touch Touch Screen (Digitizer page 0x0D / Touch Screen 0x04) so macOS 27.3 takes
// the panel as a direct-touch display: IOHIDEventDriver parses eight Finger logical collections with
// collection dispatch (from Untouch) and Finger transducers (from Touch Valid), marks the service
// DisplayIntegrated, and WindowServer/BackBoard routes direct touches when displayUUID matches the panel's
// IOMFBUUID. Written from the HID 1.11 specification and HID Usage Tables; no Apple descriptor or payload.
//
// Report (ID 1, 49 bytes): eight 6-byte slots.
//   byte 0: bit 0 Tip Switch, bit 1 In Range, bit 2 Touch Valid, bit 3 Untouch (with Tip: cancel), bits 4-7 zero
//   byte 1: Contact Identifier (0 = empty slot; TouchNative.h uses slot + 1, keeping BackBoard path index < 30)
//   bytes 2-3: X (LE16, 0..32767)
//   bytes 4-5: Y (LE16, 0..32767)
#ifndef ERHAI_TOUCH_SCREEN_HID_H
#define ERHAI_TOUCH_SCREEN_HID_H
#include <stdint.h>
#include "TouchBoard.h"

namespace erhaitouch {

// Vendor 0x1af4 matches ErhaiTouchHID; product 'TS', location 'ETS\0'.
// Never use Apple's vendor ID or "Apple" manufacturer string, or AppleMultitouchHIDService would claim the service.
constexpr uint32_t kScreenVendorId = 0x1af4;
constexpr uint32_t kScreenProductId = 0x5453;
constexpr uint32_t kScreenLocationId = 0x45545300;
constexpr unsigned kScreenSlots = 8;
constexpr unsigned kScreenSlotBytes = 6;
constexpr unsigned kScreenReportBytes = 1 + kScreenSlots * kScreenSlotBytes;   // 49
constexpr uint8_t kScreenReportId = 1;
constexpr int32_t kScreenMax = 32767;
constexpr int32_t kScreenPhysW = erhaitouchboard::panel_width_tenths_mm;
constexpr int32_t kScreenPhysH = erhaitouchboard::panel_height_tenths_mm;

// HID Usage Tables constants (pages 0x01 and 0x0D).
constexpr uint8_t kPageGenericDesktop = 0x01, kPageDigitizer = 0x0d;
constexpr uint8_t kUsageX = 0x30, kUsageY = 0x31;
constexpr uint8_t kUsageTouchScreen = 0x04, kUsageFinger = 0x22, kUsageInRange = 0x32, kUsageUntouch = 0x34,
                  kUsageTipSwitch = 0x42, kUsageTouchValid = 0x47, kUsageContactId = 0x51;
constexpr uint8_t kSlotTip = 0x01, kSlotInRange = 0x02, kSlotValid = 0x04, kSlotUntouch = 0x08;

struct ScreenDescriptor {
  uint8_t bytes[768];
  unsigned length;
};

constexpr ScreenDescriptor makeScreenDescriptor(int32_t physW = kScreenPhysW, int32_t physH = kScreenPhysH)
{
  ScreenDescriptor d = {};
  unsigned n = 0;
  auto item = [&](uint8_t tag, int32_t value, unsigned size) {
    d.bytes[n++] = uint8_t(tag | size);
    for (unsigned i = 0; i < size; ++i) d.bytes[n++] = uint8_t(uint32_t(value) >> (8 * i));
  };
  item(0x04, kPageDigitizer, 1); item(0x08, kUsageTouchScreen, 1);   // Usage Page (Digitizer), Usage (Touch Screen)
  item(0xa0, 0x01, 1);                                               // Collection (Application)
  item(0x84, kScreenReportId, 1);                                    //   Report ID (1)
  for (unsigned s = 0; s < kScreenSlots; ++s) {
    item(0x04, kPageDigitizer, 1); item(0x08, kUsageFinger, 1);      //   Usage Page (Digitizer), Usage (Finger)
    item(0xa0, 0x02, 1);                                             //   Collection (Logical)
    item(0x64, 0, 1); item(0x54, 0, 1);                              //     Unit (none), Unit Exponent (0)
    item(0x34, 0, 1); item(0x44, 0, 1);                              //     Physical 0..0 (= logical)
    item(0x08, kUsageTipSwitch, 1); item(0x08, kUsageInRange, 1);    //     Usage (Tip Switch), Usage (In Range)
    item(0x08, kUsageTouchValid, 1); item(0x08, kUsageUntouch, 1);   //     Usage (Touch Valid), Usage (Untouch)
    item(0x14, 0, 1); item(0x24, 1, 1);                              //     Logical 0..1
    item(0x74, 1, 1); item(0x94, 4, 1); item(0x80, 0x02, 1);         //     1 bit x 4, Input (Data, Variable, Absolute)
    item(0x94, 4, 1); item(0x80, 0x03, 1);                           //     1 bit x 4, Input (Constant, Variable): padding
    item(0x08, kUsageContactId, 1);                                  //     Usage (Contact Identifier)
    item(0x24, 255, 2);                                              //     Logical 0..255
    item(0x74, 8, 1); item(0x94, 1, 1); item(0x80, 0x02, 1);         //     8 bits, Input (Data, Variable, Absolute)
    item(0x04, kPageGenericDesktop, 1);                              //     Usage Page (Generic Desktop)
    item(0x24, kScreenMax, 2);                                       //     Logical 0..32767
    item(0x64, 0x11, 1); item(0x54, 0x0e, 1);                        //     Unit (SI linear: cm), Unit Exponent (-2): 0.1 mm
    item(0x74, 16, 1); item(0x94, 1, 1);                             //     16 bits x 1
    item(0x44, physW, 2); item(0x08, kUsageX, 1);                    //     Physical 0..physW, Usage (X)
    item(0x80, 0x02, 1);                                             //     Input (Data, Variable, Absolute)
    item(0x44, physH, 2); item(0x08, kUsageY, 1);                    //     Physical 0..physH, Usage (Y)
    item(0x80, 0x02, 1);                                             //     Input (Data, Variable, Absolute)
    d.bytes[n++] = 0xc0;                                             //   End Collection
  }
  d.bytes[n++] = 0xc0;                                               // End Collection
  d.length = n;
  return d;
}

constexpr ScreenDescriptor kScreenDescriptor = makeScreenDescriptor();
static_assert(kScreenDescriptor.length < sizeof kScreenDescriptor.bytes, "descriptor buffer");
static_assert(kScreenPhysW > 0 && kScreenPhysW <= 32767, "panel physical width");
static_assert(kScreenPhysH > 0 && kScreenPhysH <= 32767, "panel physical height");

struct ScreenSlot {
  uint8_t flags;      // kSlotTip | kSlotInRange | kSlotValid | kSlotUntouch
  uint8_t contact;    // 0: empty
  uint16_t x, y;      // 0..32767
};

inline uint16_t screenScale(int32_t v, int32_t size)
{
  if (size < 2) return 0;
  if (v < 0) v = 0;
  if (v > size - 1) v = size - 1;
  return uint16_t(int64_t(v) * kScreenMax / (size - 1));
}

// Validate canonical 8-4-4-4-12 UUID string for displayUUID.
inline bool screenUuidValid(const char *u)
{
  if (!u) return false;
  for (unsigned i = 0; i < 36; ++i) {
    const char c = u[i];
    if (i == 8 || i == 13 || i == 18 || i == 23) {
      if (c != '-') return false;
    } else if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) {
      return false;
    }
  }
  return u[36] == 0;
}

inline unsigned screenReport(const ScreenSlot slots[kScreenSlots], uint8_t out[kScreenReportBytes])
{
  out[0] = kScreenReportId;
  for (unsigned s = 0; s < kScreenSlots; ++s) {
    uint8_t *p = out + 1 + s * kScreenSlotBytes;
    p[0] = uint8_t(slots[s].flags & 0x0f);
    p[1] = slots[s].contact;
    p[2] = uint8_t(slots[s].x);
    p[3] = uint8_t(slots[s].x >> 8);
    p[4] = uint8_t(slots[s].y);
    p[5] = uint8_t(slots[s].y >> 8);
  }
  return kScreenReportBytes;
}

}  // namespace erhaitouch
#endif
