/* SPDX-License-Identifier: APSL-2.0 */
/* sm8750_pm_level_off: only INVALID_PARAMETERS turns a cpuidle level off; success (a quick return included), DENIED and the other
 * PSCI errors keep it. */
#include <assert.h>
#include <stdio.h>

#include "sm8750_pm_policy.h"

int
main(void)
{
	assert(sm8750_pm_level_off(-2));
	assert(!sm8750_pm_level_off(0));    /* suspended, or back at once for a pending wakeup */
	assert(!sm8750_pm_level_off(-3));   /* DENIED */
	assert(!sm8750_pm_level_off(-1));   /* NOT_SUPPORTED */
	assert(!sm8750_pm_level_off(-9));   /* INVALID_ADDRESS */
	printf("kernel-cpuidle-level: all tests passed\n");
	return 0;
}
