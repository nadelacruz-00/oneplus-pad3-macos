// Origin: https://github.com/lenzhang/UniXNU-xiaomipad8pro, 751a0a12a6169c1af1d1d9f3e2b7ae2a8bd004cb
// SPDX-License-Identifier: BSD-2-Clause-Patent
// The Sm8750Torch service's interface, header only (no link dependency): the names other code uses to reach it.
//
// From macOS (an administrator, IORegistryEntrySetCFProperties on the service of class "Sm8750Torch"; erhai-torch):
//   "sm8750-torch-set"      a number: the lamp current in mA (0 = off; clamped to sm8750-torch-max-ma), or a boolean (true = on at
//                           sm8750-torch-ma, false = off)
//   "sm8750-torch-seconds"  optional, with an on: the auto-off time in seconds (default sm8750-torch-timeout, 32-bit seconds)
// Published on the service: "sm8750-torch" (the level), "sm8750-torch-survey" (level 1's summary line), "sm8750-torch-state" (one line:
// "on 50 mA (2 x 25 mA, itarget 4), off in 287 s", "off (the time limit)", or "unavailable: <why>"), "sm8750-torch-lit" (boolean),
// "sm8750-torch-ma" (the lamp current now, 0 when off).
//
// From another driver (IOService::callPlatformFunction on the service, found by class name; never blocks on the PMIC):
//   "Sm8750TorchSet"     param1 = mA (uintptr_t; 0 = off), param2 = seconds (0 = the default), param3 = the caller's name (a
//                        static C string, logged)
//   "Sm8750TorchToggle"  param1 = the caller's name: on at sm8750-torch-ma when off, else off
//   "Sm8750TorchStatus"  param1 = char buffer, param2 = its size (uintptr_t): the state line (copied under the service's lock)
// The USB console's hook (PianoDwc3 is not changed by this driver; docs/drivers/torch.md section 5 has the ~15 lines it would add):
// a monitor command "torch [on [mA] [s] | off | status]" that calls Sm8750TorchSet / Sm8750TorchStatus as above.
#ifndef SM8750_TORCH_CLIENT_H
#define SM8750_TORCH_CLIENT_H

namespace sm8750torch {

constexpr const char *kServiceClass = "Sm8750Torch";
constexpr const char *kFunctionSet = "Sm8750TorchSet";
constexpr const char *kFunctionToggle = "Sm8750TorchToggle";
constexpr const char *kFunctionStatus = "Sm8750TorchStatus";
constexpr const char *kPropertySet = "sm8750-torch-set";
constexpr const char *kPropertySeconds = "sm8750-torch-seconds";
constexpr const char *kPropertyState = "sm8750-torch-state";
constexpr const char *kPropertyLit = "sm8750-torch-lit";
constexpr const char *kPropertyMa = "sm8750-torch-ma";
constexpr const char *kPropertySurvey = "sm8750-torch-survey";

}  // namespace sm8750torch
#endif
