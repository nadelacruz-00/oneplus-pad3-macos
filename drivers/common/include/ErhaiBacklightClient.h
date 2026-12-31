// SPDX-License-Identifier: BSD-2-Clause-Patent
// The board's backlight service for the display driver: found by its name (Sm8750BoardServices.h) and asked through
// callPlatformFunction, so nothing links against it.
//   "ErhaiBacklightDisplay"  param1 = on (0/1), param2 = the system power state, param3 = WindowServer's (setAPIPowerState) power
//                            state, param4 non-null = wait until the panel's light follows
#ifndef SM8750_BACKLIGHT_CLIENT_H
#define SM8750_BACKLIGHT_CLIENT_H
#include <IOKit/IOService.h>
#include "Sm8750BoardServices.h"

namespace erhaibacklight {

constexpr const char *kFunctionDisplay = "ErhaiBacklightDisplay";

// Looked up until found once, then kept: it never terminates. Not for a gated or interrupt context (the lookup takes the
// registry's locks): NativeGopDisplay uses a publish notification there.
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

}  // namespace erhaibacklight
#endif
