// SPDX-License-Identifier: BSD-2-Clause-Patent
// The ErhaiBacklight service's interface for other drivers, header only (no link dependency: a caller finds the service by its
// name, Sm8750BoardServices.h, and calls IOService::callPlatformFunction, which every IOService has):
//   "ErhaiBacklightDisplay"  param1 = on (0/1), param2 = the system power state, param3 = WindowServer's (setAPIPowerState)
//                            power state: NativeGopDisplay's display power, from its do_power_state_change_gated (erhai-backlight>=2)
//   "ErhaiBacklightStep"     param1 = steps (intptr_t, + brighter, - darker), param2 = the caller's name (a static C string)
//   "ErhaiBacklightAmbient"  param1 = a target of the ambient light policy, permille of the code range (intptr_t; -1 leaves
//                            automatic mode), param2 = the caller's name, param3 = the lux it came from (uintptr_t); only with
//                            erhai-backlight-auto=1 (else kIOReturnUnsupported). Sm8750Sensors' sm8750-sensors-light-target property is
//                            read as well (docs/drivers/sensors.md 5a.4)
// Both only record the request and wake the service's thread: they never wait for I2C, so a gated or interrupt-free caller is fine.
// NativeGopDisplay also publishes "sm8750-display-power" (a boolean, on itself) with each change, which the service reads as well.
//
// KeyWatch turns a producer's keyboard and consumer reports into steps: consumer usage 0x6F (Display Brightness Increment) and 0x70
// (Display Brightness Decrement), HID Usage Tables 1.4 section 15, on the press; and the combo Right Ctrl + 1 (darker) / Right Ctrl + 2
// (brighter), the F1/F2 places of a Mac keyboard's brightness keys. Callers send the reports to macOS unchanged as well. A producer
// takes it behind erhai-backlight-keys=1 (keysEnabled()); without it nothing changes.
// Integration in a producer (Sm8750Dwc3's HID thread does this; ErhaiKeyboard can do the same in its report dispatch):
//   static erhaibacklight::KeyWatch gBrightnessKeys;
//   if (erhaibacklight::keysEnabled()) erhaibacklight::step(gBrightnessKeys.consumer(usage), "the cover");     // report 6
//   if (erhaibacklight::keysEnabled()) erhaibacklight::step(gBrightnessKeys.keyboard(report9), "the cover");  // report 5
// (report9: the keyboard report as the cover sent it, before ErhaiKeyboard's Fn-row filter turns Right Ctrl + 1 into F1)
#ifndef SM8750_BACKLIGHT_CLIENT_H
#define SM8750_BACKLIGHT_CLIENT_H
#include <stdint.h>
#include "Sm8750BoardServices.h"

namespace erhaibacklight {

constexpr const char *kFunctionDisplay = "ErhaiBacklightDisplay";
constexpr const char *kFunctionStep = "ErhaiBacklightStep";
constexpr const char *kFunctionAmbient = "ErhaiBacklightAmbient";   // = sm8750rotate::kFunctionAmbient (AmbientBacklight.h)
// Sm8750Sensors' level 4 properties (sensors.md section 5) the automatic mode reads.
constexpr const char *kSensorsTargetProperty = "sm8750-sensors-light-target", *kSensorsSeqProperty = "sm8750-sensors-seq",
                     *kSensorsLuxProperty = "sm8750-sensors-lux";
constexpr const char *kDisplayPowerProperty = "sm8750-display-power";
constexpr uint16_t kUsageBrightnessUp = 0x6f, kUsageBrightnessDown = 0x70;
constexpr uint8_t kModRightCtrl = 0x10, kUsageKey1 = 0x1e, kUsageKey2 = 0x1f;

class KeyWatch {
 public:
  // A consumer report's usage (0: released): +1 / -1 on the press of a brightness usage, else 0.
  int consumer(uint16_t usage)
  {
    const uint16_t previous = usage_;
    usage_ = usage;
    if (usage == previous) return 0;
    return usage == kUsageBrightnessUp ? 1 : usage == kUsageBrightnessDown ? -1 : 0;
  }
  // A 9-byte keyboard report {ID, modifiers, reserved, six usages}: +1 / -1 when the combo's key goes down with Right Ctrl held.
  int keyboard(const uint8_t *report)
  {
    bool one = false, two = false;
    for (unsigned i = 3; i < 9; ++i) {
      one = one || report[i] == kUsageKey1;
      two = two || report[i] == kUsageKey2;
    }
    const bool ctrl = report[1] & kModRightCtrl;
    const uint8_t held = uint8_t((ctrl && one ? 1 : 0) | (ctrl && two ? 2 : 0));
    const int delta = ((held & 2) && !(held_ & 2) ? 1 : 0) - ((held & 1) && !(held_ & 1) ? 1 : 0);
    held_ = held;
    return delta;
  }

 private:
  uint16_t usage_ = 0;
  uint8_t held_ = 0;
};

}  // namespace erhaibacklight

#ifdef KERNEL
#include <IOKit/IOService.h>
#include <pexpert/pexpert.h>

namespace erhaibacklight {

// erhai-backlight-keys=1, read once.
inline bool keysEnabled()
{
  static int enabled = -1;
  if (enabled < 0) {
    uint32_t value = 0;
    enabled = PE_parse_boot_argn("erhai-backlight-keys", &value, sizeof value) && value ? 1 : 0;
  }
  return enabled == 1;
}
// The service, looked up until found once (then kept: it never terminates). Not for a gated or interrupt context (the lookup takes
// the registry's locks): NativeGopDisplay uses a publish notification instead.
inline IOService *service()
{
  static IOService *volatile found = nullptr;
  if (IOService *s = found) return s;
  OSDictionary *matching = IOService::nameMatching(SM8750_BACKLIGHT_SERVICE);
  IOService *s = matching ? IOService::copyMatchingService(matching) : nullptr;
  OSSafeReleaseNULL(matching);
  if (s && !__sync_bool_compare_and_swap(&found, nullptr, s)) s->release();
  return found;
}
// A light target for the automatic mode (Sm8750Sensors' kext, if it calls rather than publishes): permille, or -1 to leave.
inline bool ambient(int32_t permille, uint32_t lux, const char *source)
{
  IOService *s = service();
  return s && s->callPlatformFunction(kFunctionAmbient, false, reinterpret_cast<void *>(intptr_t(permille)), const_cast<char *>(source),
                                      reinterpret_cast<void *>(uintptr_t(lux)), nullptr) == kIOReturnSuccess;
}
inline bool step(int delta, const char *source)
{
  if (!delta) return false;
  IOService *s = service();
  return s && s->callPlatformFunction(kFunctionStep, false, reinterpret_cast<void *>(intptr_t(delta)), const_cast<char *>(source),
                                      nullptr, nullptr) == kIOReturnSuccess;
}

}  // namespace erhaibacklight
#endif
#endif
