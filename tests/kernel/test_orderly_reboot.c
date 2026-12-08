// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host test for orderly reboot(2) boot-guard policy (piano_orderly_policy.h).

#include <assert.h>
#include <stdint.h>

#include "piano_orderly_policy.h"

static void
test_decide(void)
{
	/* Unarmed guard takes no action. */
	assert(piano_orderly_decide(false, false, true, 1000ULL, false, 2) == PIANO_ORDERLY_NONE);

	/* RB_PANIC and piano-reset-to=bootloader preserve current reason. */
	assert(piano_orderly_decide(true, false, true, 1000ULL, true, 2) == PIANO_ORDERLY_PANIC);
	assert(piano_orderly_decide(true, true, true, 1000ULL, false, 2) == PIANO_ORDERLY_KEEP);

	/* One-time selector (piano-reset-to=normal) already set reason 0. */
	assert(piano_orderly_decide(true, false, true, 1000ULL, false, 0) == PIANO_ORDERLY_ALREADY_NORMAL);

	/* Milestone exec required when need_exec is true. */
	assert(piano_orderly_decide(true, false, true, 0ULL, false, 2) == PIANO_ORDERLY_NO_MILESTONE);

	/* Normal restoration after milestone exec or when need_exec is false. */
	assert(piano_orderly_decide(true, false, true, 1000ULL, false, 2) == PIANO_ORDERLY_NORMAL);
	assert(piano_orderly_decide(true, false, false, 0ULL, false, 2) == PIANO_ORDERLY_NORMAL);
}

static void
test_claim_and_release(void)
{
	uint32_t word = 0;

	/* Fresh word: claim succeeds, marks WRITING, release marks STARTED and clears WRITING. */
	assert(piano_orderly_claim(&word));
	assert((word & PIANO_RESTART_WRITING) != 0);
	assert(!piano_restart_is_started(&word));
	piano_orderly_release(&word);
	assert((word & PIANO_RESTART_WRITING) == 0);
	assert(piano_restart_is_started(&word));

	/* Subsequent claim after STARTED fails. */
	assert(!piano_orderly_claim(&word));

	/* Concurrent guard write in progress blocks claim. */
	word = 0;
	assert(piano_restart_guard_enter(&word));
	assert(!piano_orderly_claim(&word));
	piano_restart_guard_leave(&word);
	assert(piano_orderly_claim(&word));
	piano_orderly_release(&word);
}

int
main(void)
{
	test_decide();
	test_claim_and_release();
	return 0;
}
