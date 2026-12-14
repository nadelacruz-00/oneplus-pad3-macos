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
struct Sm8750DpuScanoutDiagnostics;

namespace sm8750dpu {

// One driver log line, in pieces of the console's 254 characters, each after the first starting with "Sm8750Dpu: + "
// (drivers/common/log/LogLine.h).
inline void vlog(const char *fmt, va_list ap) { erhai_log::vlogf("Sm8750Dpu: ", fmt, ap); }

// sm8750-dpu=2: B1b's ladder (sm8750-dpu-flip=N, docs/drivers/dpu.md section 8) on the calling thread, after the survey s and m
// (smmuLevel: sm8750-dpu-smmu, 3 lets a bank the boot loader translates be walked and taken over). Step 4 does not return while
// it serves: the thread then watches the surface on the panel (sm8750-dpu-watch) and logs the summaries.
void flipRun(IOService *owner, const Survey &s, const SmmuSurvey &m, uint32_t smmuLevel);

// Sm8750Dpu::callPlatformFunction: true when name is "Sm8750DpuFlip" (Sm8750DpuFlipClient.h), with *result set.
bool flipFunction(const OSSymbol *name, void *request, void *handoff, IOReturn *result);
bool vsyncFunction(const OSSymbol *name, void *request, IOReturn *result);
IOReturn scanoutRead(Sm8750DpuScanoutRequest *request, Sm8750DpuScanoutDiagnostics *diagnostics);

// Serializes timing and PCC transactions with flips.
IOLock *flipTransactionLock();
void flipInvalidateCleanEpochs();   // caller holds flipTransactionLock()
uint32_t flipPendingUnderruns(bool clear);   // underruns acknowledged by the interrupt handler

// The panel worker calls these as a pair after the flip ladder has finished.
void flipPanelBegin();
void flipPanelEnd(bool paused);

}  // namespace sm8750dpu
