// SPDX-License-Identifier: BSD-2-Clause-Patent
// The board's backlight service (ErhaiBacklightClient.h) for a panel without a backlight: its brightness is a DCS command, sent by
// Sm8750Dpu's panel worker between two pictures. This service only passes the requests on, the latest one counts.
#include <IOKit/IOService.h>
#include <IOKit/IOLib.h>
#include <libkern/c++/OSSymbol.h>
#include <Sm8750BacklightProperties.h>
#include <Sm8750BoardServices.h>
#include "DpuBacklight.h"
#include "DpuCommandPanel.h"

using namespace sm8750dpu::panel;

class Sm8750DcsBacklight : public IOService {
  OSDeclareDefaultStructors(Sm8750DcsBacklight)

 public:
  using IOService::callPlatformFunction;
  IOReturn callPlatformFunction(const OSSymbol *name, bool wait, void *p1, void *p2, void *p3, void *p4) override;
};
OSDefineMetaClassAndStructors(Sm8750DcsBacklight, IOService)

namespace {
constexpr auto &kFirst = sm8750dpu::kLuminance[0], &kLast = sm8750dpu::kLuminance[kLuminanceCount - 1];
constexpr sm8750backlight::Range kRange{{kFirst.level, kLast.level}, {kFirst.nits, nitsOf((kFirst.level + kLast.level) / 2), kLast.nits}};
Sm8750DcsBacklight *gBacklight;
}  // namespace

IOReturn Sm8750DcsBacklight::callPlatformFunction(const OSSymbol *name, bool wait, void *p1, void *p2, void *p3, void *p4)
{
  if (name && name->isEqualTo("ErhaiBacklightNits")) {
    const int32_t nits = int32_t(uintptr_t(p1));
    return nits < 0 ? kIOReturnBadArgument : panelLight(false, levelOf(uint32_t(nits)), false);
  }
  if (name && name->isEqualTo("ErhaiBacklightDisplay")) return panelLight(true, p1 != nullptr, p4 != nullptr);
  return IOService::callPlatformFunction(name, wait, p1, p2, p3, p4);
}

void backlightPublish(uint32_t level)
{
  if (gBacklight) sm8750backlight::publish(*gBacklight, kRange, level, nitsOf(level));
}

void backlightStart(IOService *dpu, uint32_t level)
{
  Sm8750DcsBacklight *s = OSTypeAlloc(Sm8750DcsBacklight);
  if (!s || !s->init() || !s->attach(dpu) || !s->start(dpu)) {
    IOLog("Sm8750Dpu: panel: no backlight service\n");
    OSSafeReleaseNULL(s);
    return;
  }
  gBacklight = s;
  backlightPublish(level);
  sm8750backlight::publishCalibration(*s, kRange);
  s->setName(SM8750_BACKLIGHT_SERVICE);
  s->registerService();
}
