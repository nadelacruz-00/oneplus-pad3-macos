// SPDX-License-Identifier: BSD-2-Clause-Patent
// Sm8750Dpu B1b in the kernel (DpuFlip.cpp).
#pragma once
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOReturn.h>
#include <string.h>
#include <LogLine.h>
#include "DpuSurvey.h"

class IOService;
class OSSymbol;
struct Sm8750DpuScanoutRequest;
struct Sm8750DpuOutputRequest;
struct Sm8750DpuTiming;

namespace sm8750dpu {

// One driver log line, in pieces of the console's 254 characters, each after the first starting with "Sm8750Dpu: + "
// (drivers/common/log/LogLine.h).
inline void vlog(const char *fmt, va_list ap) { erhai_log::vlogf("Sm8750Dpu: ", fmt, ap); }

// sm8750-dpu=2: B1b's ladder (sm8750-dpu-flip=N, docs/drivers/dpu.md section 8) on the calling thread, after the survey s and m.
// Step 4 does not return while it serves: the thread then watches the surface on the panel.
void flipRun(IOService *owner, const Survey &s, const SmmuSurvey &m);

// Sm8750Dpu::callPlatformFunction: true when name is "Sm8750DpuFlip" (Sm8750DpuFlipClient.h), with *result set.
bool flipFunction(const OSSymbol *name, void *request, void *handoff, IOReturn *result);
bool vsyncFunction(const OSSymbol *name, void *request, IOReturn *result);
IOReturn scanoutRead(Sm8750DpuScanoutRequest *request);
void panelBandwidth(uint32_t kbps);                         // Sm8750Dpu.cpp: of its mode
#if !SM8750_DPU_COMMAND_PANEL
IOReturn modeFunction(unsigned mode);                       // Sm8750DpuFlipClient.h
uint32_t modeNow();                                         // Sm8750DpuFlipClient.h
IOReturn steadyFunction(bool on);                           // Sm8750DpuSteady.h
#endif
#if SM8750_DPU_EXTERNAL
IOReturn outputFunction(Sm8750DpuOutputRequest *request);   // Sm8750DpuOutput.h
bool externalHeld();         // it needs the display's power
void externalBandwidth(const Sm8750DpuTiming &timing);      // Sm8750Dpu.cpp; no timing, none
#else
inline bool externalHeld() { return false; }
#endif

// The display's power (Sm8750Dpu.cpp). Whoever works on the display without the flips' lock holds it meanwhile. System sleep takes it
// before it turns the display off and gives it back once the display is rebuilt, so that everyone else waits for that.
void displayPowerTake();
void displayPowerGive();
void displayPowerSet(bool on);   // system sleep's
bool displayPowered();           // for its holder: false for good after a wake that could not rebuild the display

// Serializes timing and PCC transactions with flips.
IOLock *flipTransactionLock();
uint32_t flipRefresh();   // Hz, of the mode the panel was last set to

// The panel worker calls these as a pair after the flip ladder has finished.
void flipPanelBegin();
void flipPanelEnd(bool paused);

#if SM8750_DPU_COMMAND_PANEL
// The picture's side of a DCS transfer (DpuCommandPanel.h's Link): the flips' lock is held from stop() and show() to resume() or dark().
// Only after the flip ladder, which found the link.
struct PanelLink {
  bool stop();
  void resume();
  void dark();
  bool show();
  void setTeCount(uint32_t clocks);
  // Around another CTL flush on the same path (the PCC's); the caller holds flipTransactionLock().
  void beforeFlush();
  void afterFlush();
};
// The kernel panics: the boot framebuffer on the panel. IOPlatformPanicAction comes on one CPU and before the kernel writes why it
// panics: nothing here takes a lock, so the console is not turned on again if the desktop had taken the screen.
void flipCrash();
#endif

}  // namespace sm8750dpu
