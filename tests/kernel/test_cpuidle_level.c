/* SPDX-License-Identifier: APSL-2.0 */
/* The idle level of a CPU (sm8750_pm_policy.h): which answers of PSCI turn one off, and what an idle period and a latency hold allow. */
#include <assert.h>
#include <stdio.h>

#include "sm8750_pm_policy.h"

/* The level for the last CPU of the E cluster to go idle, all of it for IDLE_US, under a hold of LATENCY_US on it or on CLUSTER. */
static int
level_on(uint64_t idle_us, uint32_t latency_us, uint32_t cluster_latency_us)
{
	static const uint8_t disabled[SM8750_PM_LEVELS];
	uint64_t residency[SM8750_PM_LEVELS];
	uint32_t param;
	for (int l = 0; l < SM8750_PM_LEVELS; l++) {
		residency[l] = sm8750_pm_residency_us(sm8750_pm_states_e, l);
	}
	const struct sm8750_pm_pick p = {
		.table = sm8750_pm_states_e, .residency = residency, .disabled = disabled, .max = 2, .until = idle_us,
		.latency_us = latency_us, .idle = 0x3f, .cluster_mask = 0x3f, .all_mask = 0xff, .cluster_until = idle_us,
		.cluster_latency_us = cluster_latency_us,
	};
	return sm8750_pm_pick_cpu(&p) == 0 ? 0 : sm8750_pm_pick_domain(&p, &param);
}

static int
cluster_level(uint64_t idle_us, uint32_t latency_us)
{
	return level_on(idle_us, latency_us, latency_us);
}

int
main(void)
{
	assert(sm8750_pm_level_off(-2));
	assert(!sm8750_pm_level_off(0));    /* suspended, or back at once for a pending wakeup */
	assert(!sm8750_pm_level_off(-3));   /* DENIED */
	assert(!sm8750_pm_level_off(-1));   /* NOT_SUPPORTED */
	assert(!sm8750_pm_level_off(-9));   /* INVALID_ADDRESS */

	/* cl5: 9144 us in the state after 2150 us on the way in; 1983 us out */
	assert(cluster_level(9144 + 2150 - 1, UINT32_MAX) == 1 && cluster_level(9144 + 2150, UINT32_MAX) == 2);
	assert(cluster_level(20000, 2150 + 1983 - 1) == 1 && cluster_level(20000, 2150 + 1983) == 2);
	/* a hold on another CPU of the cluster keeps the cluster up, not this CPU */
	assert(level_on(20000, UINT32_MAX, 100) == 1);
	/* the CPU's own state as Linux's governor has it: residency and exit alone */
	assert(cluster_level(560, 129) == 1 && cluster_level(559, 129) == 0 && cluster_level(560, 128) == 0);

	printf("kernel-cpuidle-level: all tests passed\n");
	return 0;
}
