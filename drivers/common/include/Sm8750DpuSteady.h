// SPDX-License-Identifier: BSD-2-Clause-Patent
// The Sm8750Dpu service keeps the panel at its rate for a still picture too while p1 is not 0. For a touch controller that finds the
// pen between the panel's frames. Does not block; the panel may be asleep.
//   service->callPlatformFunction(kSm8750DpuSteadyFunction, false, p1, nullptr, nullptr, nullptr)
#pragma once
#define kSm8750DpuSteadyFunction "Sm8750DpuSteady"
