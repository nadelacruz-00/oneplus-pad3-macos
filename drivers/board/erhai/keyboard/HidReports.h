// SPDX-License-Identifier: BSD-2-Clause-Patent
// Keyboard descriptor from UniXNU-xiaomipad8pro package/ErhaiKeyboard/HidDescriptors.h,
// 3365412ecd7bfe63fd7a7c83e309a25c8bec6119. The cover sends two simultaneous consumer usages.
#pragma once
#include <stdint.h>
namespace erhaikbd {
constexpr uint8_t kKeyboardDescriptor[] = {
  0x05, 0x01,         // Usage Page (Generic Desktop)
  0x09, 0x06,         // Usage (Keyboard)
  0xa1, 0x01,         // Collection (Application)
  0x85, 0x05,         //   Report ID (5)
  0x05, 0x07,         //   Usage Page (Keyboard/Keypad)
  0x19, 0xe0,         //   Usage Minimum (Left Control)
  0x29, 0xe7,         //   Usage Maximum (Right GUI)
  0x15, 0x00,         //   Logical Minimum (0)
  0x25, 0x01,         //   Logical Maximum (1)
  0x75, 0x01,         //   Report Size (1)
  0x95, 0x08,         //   Report Count (8)
  0x81, 0x02,         //   Input (Data, Variable, Absolute): the modifiers
  0x06, 0xff, 0x00,   //   Usage Page (Apple Vendor Top Case)
  0x09, 0x03,         //   Usage (Keyboard Fn)
  0x95, 0x01,         //   Report Count (1)
  0x81, 0x02,         //   Input (Data, Variable, Absolute): fn, the Globe key
  0x75, 0x07,         //   Report Size (7)
  0x81, 0x01,         //   Input (Constant): the rest of the boot report's reserved byte
  0x05, 0x08,         //   Usage Page (LEDs)
  0x19, 0x01,         //   Usage Minimum (Num Lock)
  0x29, 0x05,         //   Usage Maximum (Kana)
  0x75, 0x01,         //   Report Size (1)
  0x95, 0x05,         //   Report Count (5)
  0x91, 0x02,         //   Output (Data, Variable, Absolute)
  0x75, 0x03,         //   Report Size (3)
  0x95, 0x01,         //   Report Count (1)
  0x91, 0x01,         //   Output (Constant): padding
  0x05, 0x07,         //   Usage Page (Keyboard/Keypad)
  0x19, 0x00,         //   Usage Minimum (0)
  0x2a, 0xff, 0x00,   //   Usage Maximum (255)
  0x15, 0x00,         //   Logical Minimum (0)
  0x26, 0xff, 0x00,   //   Logical Maximum (255)
  0x75, 0x08,         //   Report Size (8)
  0x95, 0x06,         //   Report Count (6)
  0x81, 0x00,         //   Input (Data, Array): the keys
  0xc0,               // End Collection
  0x05, 0x0c,         // Usage Page (Consumer)
  0x09, 0x01,         // Usage (Consumer Control)
  0xa1, 0x01,         // Collection (Application)
  0x85, 0x06,         //   Report ID (6)
  0x19, 0x00,         //   Usage Minimum (0)
  0x2a, 0xff, 0x03,   //   Usage Maximum (0x3ff)
  0x15, 0x00,         //   Logical Minimum (0)
  0x26, 0xff, 0x03,   //   Logical Maximum (0x3ff)
  0x75, 0x10,         //   Report Size (16)
  0x95, 0x02,         //   Report Count (two consumer usages)
  0x81, 0x00,         //   Input (Data, Array)
  0xc0,               // End Collection
};
}
