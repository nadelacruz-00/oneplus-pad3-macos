// SPDX-License-Identifier: APSL-2.0
// Host test for LLCC ISLAND1 planning and bank-count calculation (sm8750_pm_blockers.h).

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "sm8750_pm_blockers.h"

static void
test_already_reserved(void)
{
	struct sm8750_llcc_plan p = sm8750_llcc_plan_island1(
	    0x06000000u, 4u << 28, 0u, SM8750_LLCC_ISLAND1_RES, 0u, SM8750_LLCC_ISLAND1_ATTR2, 124u);
	assert(p.status == SM8750_LLCC_PLAN_ALREADY_RESERVED);
	assert(p.banks == 4u);
}

static void
test_bank_count_not_hardcoded_4(void)
{
	/* Verify attr3_want scales inversely with num_banks read from bank0 COMMON_STATUS0[31:28]. */
	struct sm8750_llcc_plan p2 = sm8750_llcc_plan_island1(0x06000000u, 2u << 28, 0u, 0u, 0x7FFFFFFFu, 0u, 0u);
	assert(p2.status == SM8750_LLCC_PLAN_PROGRAM);
	assert(p2.banks == 2u);
	assert(p2.attr3_want == (((7936ULL * 1024ULL) / 2ULL) >> 6));

	struct sm8750_llcc_plan p4 = sm8750_llcc_plan_island1(0x06000000u, 4u << 28, 0u, 0u, 0x7FFFFFFFu, 0u, 0u);
	assert(p4.status == SM8750_LLCC_PLAN_PROGRAM);
	assert(p4.banks == 4u);
	assert(p4.attr3_want == (((7936ULL * 1024ULL) / 4ULL) >> 6));
	assert(p2.attr3_want != p4.attr3_want);

	struct sm8750_llcc_plan p8 = sm8750_llcc_plan_island1(0x06000000u, 8u << 28, 0u, 0u, 0x7FFFFFFFu, 0u, 0u);
	assert(p8.status == SM8750_LLCC_PLAN_PROGRAM);
	assert(p8.banks == 8u);
	assert(p8.attr3_want == (((7936ULL * 1024ULL) / 8ULL) >> 6));
	assert(sm8750_llcc_verify_island1(&p8, p8.attr0_want, p8.attr1_want, p8.attr2_want, p8.attr3_want));
}

static void
test_refuse_cases(void)
{
	/* Active slice in TRP_STATUS (AND view bit 0 set). */
	struct sm8750_llcc_plan active = sm8750_llcc_plan_island1(0x06000000u, 4u << 28, 1u, 0u, 0u, 0u, 0u);
	assert(active.status == SM8750_LLCC_PLAN_ACTIVE);

	/* Missing / invalid bank count in COMMON_STATUS0. */
	struct sm8750_llcc_plan bad_banks = sm8750_llcc_plan_island1(0x06000000u, 0u, 0u, 0u, 0u, 0u, 0u);
	assert(bad_banks.status == SM8750_LLCC_PLAN_BAD_BANKS);

	/* Pre-v6 / unmapped LLCC HW_INFO. */
	struct sm8750_llcc_plan bad_hw = sm8750_llcc_plan_island1(0xffffffffu, 4u << 28, 0u, 0u, 0u, 0u, 0u);
	assert(bad_hw.status == SM8750_LLCC_PLAN_BAD_HW);
}

int
main(void)
{
	test_already_reserved();
	test_bank_count_not_hardcoded_4();
	test_refuse_cases();
	puts("test_llcc_island: OK");
	return 0;
}
