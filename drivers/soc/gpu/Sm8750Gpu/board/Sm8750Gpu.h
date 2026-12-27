// SPDX-License-Identifier: BSD-2-Clause-Patent
// Sm8750Gpu: the Adreno830 (A830) kernel GPU driver as a k27 native kext on piano. The pieces of package/Sm8750Gpu/board:
//   Sm8750Gpu.cpp        the IOKit side: the starter (inert unless sm8750-gpu=N), the macOS AGXAccelerator, the log hooks
//   Sm8750GpuBoard.cpp   Adreno830Board from the generated DT constants and the embedded firmware, the boot arguments, adreno830_start
//   Sm8750GpuSurvey.cpp  sm8750-gpu=1: the read-only survey of power, clocks, SMMU, GMU, DRV-2 and the ZAP carve-out
#pragma once
#include <IOKit/IOTypes.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
// One console line "Sm8750Gpu: <text>" (IOLog; thread context).
void sm8750_a830_note(const char *format, ...) __attribute__((format(printf, 1, 2)));
// Fill the board, parse the boot arguments and run adreno830_start once (level 1: S0 only; 2: S1..S10, sm8750-gpu-stop honoured).
IOReturn sm8750_a830_board_start(unsigned level);
// The read-only survey of sm8750-gpu=1 (mask: Sm8750GpuSurvey* bits, sm8750-gpu-survey). Thread context; writes nothing.
void sm8750_a830_survey(uint32_t mask);
// adreno830_start's outcome as console lines (status block, the last failure, stage times).
void sm8750_a830_report(IOReturn result);
// The GPU SMMU's route of every GPU-side stream ID (read only, the GPU must be on); returns how many reach memory untranslated.
unsigned sm8750_a830_smmu_routes(const char *when);
#ifdef __cplusplus
}
#endif

#ifdef __cplusplus
// What the GPU may hold wired, in MiB: 75% of physical RAM while leaving at least 2 GiB for XNU,
// rounded down to 256 MiB steps and floored at 4 GiB (7168 MiB fallback when RAM size is unknown).
constexpr uint32_t sm8750_a830_memory_default(uint64_t ram_bytes)
{
  const uint64_t phys_mib = ram_bytes >> 20;
  if (!phys_mib) return 7168u;
  const uint64_t three_quarters = (phys_mib * 3u) / 4u;
  const uint64_t headroom_cap = phys_mib > 2048u ? phys_mib - 2048u : 0u;
  uint64_t cap = three_quarters < headroom_cap ? three_quarters : headroom_cap;
  cap = (cap / 256u) * 256u;
  return cap < 4096u ? 4096u : uint32_t(cap);
}
static_assert(sm8750_a830_memory_default(0) == 7168 &&
              sm8750_a830_memory_default(6ull << 30) == 4096 &&
              sm8750_a830_memory_default(8ull << 30) == 6144 &&
              sm8750_a830_memory_default(12ull << 30) == 9216 &&
              sm8750_a830_memory_default(15144ull << 20) == 11264 &&
              sm8750_a830_memory_default(16ull << 30) == 12288 &&
              sm8750_a830_memory_default(24ull << 30) == 18432,
              "the GPU's share scales with physical RAM");
#endif

enum : uint32_t {
  Sm8750GpuSurveyInputs = 1u << 0,    // board windows and interrupts, the embedded firmware against its pins (no hardware)
  Sm8750GpuSurveyGcc = 1u << 1,        // GCC's GPU clocks and votes (always-on block)
  Sm8750GpuSurveyGpuCc = 1u << 2,      // GPU_CC: PLL0, RCGs, branches, CX GDSC (only when GCC's GPU config AHB clock is enabled)
  Sm8750GpuSurveySmmu = 1u << 3,       // the GPU SMMU's global space, stream-match table, the banks in use (CX on + SMMU clock)
  Sm8750GpuSurveyGmu = 1u << 4,        // GMU CM3/HFI/AO registers, TCM version words, RSCC, CX_MISC (CX on + AHB/GMU clocks)
  Sm8750GpuSurveyDrv2 = 1u << 5,       // the apps RSC DRV-2 the driver votes through: version, TCS 0..2 state
  Sm8750GpuSurveyZap = 1u << 6,        // the ZAP carve-out's first words (last: a TZ-protected region may abort the read)
  Sm8750GpuSurveyGx = 1u << 7,         // GX GDSC state (gx_clkctl, opt-in: not in the default mask)
  Sm8750GpuSurveyDefault = 0x7f,
};
