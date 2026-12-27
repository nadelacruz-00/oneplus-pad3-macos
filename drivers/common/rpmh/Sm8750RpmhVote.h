// SPDX-License-Identifier: BSD-2-Clause-Patent
// The kernel's RPMh transport on the application processor's DRV-2 (osfmk/arm64/sm8750_rpmh.c).
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
struct sm8750_rpmh_cmd {
    uint32_t addr, data, wait;
};
// State 0 (active) waits for the resource; 2 (sleep) only updates the cache the suspend flushes.
int sm8750_rpmh_write_batch(uint32_t state, const struct sm8750_rpmh_cmd *cmds, uint32_t count);
#ifdef __cplusplus
}
#endif
