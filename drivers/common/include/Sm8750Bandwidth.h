// SPDX-License-Identifier: BSD-2-Clause-Patent
// DRAM bandwidth by need. Whoever works the DRAM says what it needs now, the GPU excepted: its GMU votes for itself. Sm8750Gpu
// defines these and votes the sum of the averages and the highest peak, as Linux's interconnect does.
#ifndef SM8750_BANDWIDTH_H
#define SM8750_BANDWIDTH_H
#include <stdint.h>

enum {
  SM8750_BANDWIDTH_DISPLAY,
  SM8750_BANDWIDTH_EXTERNAL,
  SM8750_BANDWIDTH_STORAGE,
  SM8750_BANDWIDTH_CPU0,
  SM8750_BANDWIDTH_CPU1,
  SM8750_BANDWIDTH_USERS
};

extern "C" {
// average: kB/s over all channels together; peak: kB/s of each one. More for a cluster is voted once it lasted 8 ms, for the others
// at once; less after 64 ms without more. From any context that may wake a thread, so from a scheduler callback too unless it says
// PERFCONTROL_CALLOUT_WAKE_UNSAFE. The calls for one user do not overlap.
void sm8750_bandwidth(unsigned user, uint32_t average_kbps, uint32_t peak_kbps);
// Returns once the DRAM has what a display asked for before the call: 0, or an Sm8750Rpmh status. Thread context.
int sm8750_bandwidth_settle(void);
}
#endif
