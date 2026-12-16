// SPDX-License-Identifier: APSL-2.0
// Host test for the verdict on a CPU that stopped answering (sm8750_stuck_policy.h).

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "sm8750_stuck_policy.h"

static void
test_poke_answered_wins(void)
{
	const struct sm8750_stuck_view v = { .idle_in = 100, .idle_out = 50, .in_irq = true, .poked = true, .poke_irqs = 1 };
	assert(sm8750_stuck_verdict(&v) == SM8750_STUCK_ANSWERS);
}

static void
test_silent_poke_falls_through(void)
{
	const struct sm8750_stuck_view v = { .idle_in = 100, .idle_out = 200, .irq_in = 300, .irq_out = 310, .poked = true };
	assert(sm8750_stuck_verdict(&v) == SM8750_STUCK_IN_THREAD);
}

static void
test_idle_not_left(void)
{
	const struct sm8750_stuck_view v = { .idle_in = 500, .idle_out = 400, .irq_in = 300, .irq_out = 310 };
	assert(sm8750_stuck_verdict(&v) == SM8750_STUCK_IN_IDLE);
	/* a refused IPI says nothing about whether it answers */
	const struct sm8750_stuck_view r = { .idle_in = 500, .idle_out = 400, .poked = false, .poke_irqs = 7 };
	assert(sm8750_stuck_verdict(&r) == SM8750_STUCK_IN_IDLE);
}

static void
test_idle_left_in_the_same_tick(void)
{
	const struct sm8750_stuck_view v = { .idle_in = 500, .idle_out = 500 };
	assert(sm8750_stuck_verdict(&v) == SM8750_STUCK_IN_THREAD);
}

static void
test_interrupt_not_left(void)
{
	const struct sm8750_stuck_view crumb = { .idle_in = 100, .idle_out = 200, .irq_in = 300, .irq_out = 250 };
	assert(sm8750_stuck_verdict(&crumb) == SM8750_STUCK_IN_IRQ);
	const struct sm8750_stuck_view state = { .idle_in = 100, .idle_out = 200, .irq_in = 300, .irq_out = 310, .in_irq = true };
	assert(sm8750_stuck_verdict(&state) == SM8750_STUCK_IN_IRQ);
}

static void
test_never_idled_never_interrupted(void)
{
	const struct sm8750_stuck_view v = { 0 };
	assert(sm8750_stuck_verdict(&v) == SM8750_STUCK_IN_THREAD);
}

static void
test_names(void)
{
	const int all[] = { SM8750_STUCK_ANSWERS, SM8750_STUCK_IN_IDLE, SM8750_STUCK_IN_IRQ, SM8750_STUCK_IN_THREAD };
	for (unsigned i = 0; i < sizeof(all) / sizeof(all[0]); i++) {
		assert(strcmp(sm8750_stuck_verdict_name(all[i]), "?") != 0);
		for (unsigned j = 0; j < i; j++) {
			assert(strcmp(sm8750_stuck_verdict_name(all[i]), sm8750_stuck_verdict_name(all[j])) != 0);
		}
	}
	assert(strcmp(sm8750_stuck_verdict_name(-1), "?") == 0);
	assert(strcmp(sm8750_stuck_verdict_name(4), "?") == 0);
}

static void
test_ago(void)
{
	const uint64_t frq = 19200000u;   /* CNTFRQ_EL0 on SM8750 */
	assert(sm8750_stuck_ago_us(1000, 0, frq) == -1);
	assert(sm8750_stuck_ago_us(1000, 1000, frq) == 0);
	assert(sm8750_stuck_ago_us(1000, 1001, frq) == 0);
	assert(sm8750_stuck_ago_us(frq + 5, 5, frq) == 1000000);
	assert(sm8750_stuck_ago_us(192 + 1, 1, frq) == 10);
	/* thirty days of uptime: (now - then) * 1000000 would not fit 64 bits */
	assert(sm8750_stuck_ago_us(2592000ull * frq + 1, 1, frq) == 2592000ll * 1000000);
	assert(sm8750_stuck_ago_us(10, 1, 0) == 0);
}

int
main(void)
{
	test_poke_answered_wins();
	test_silent_poke_falls_through();
	test_idle_not_left();
	test_idle_left_in_the_same_tick();
	test_interrupt_not_left();
	test_never_idled_never_interrupted();
	test_names();
	test_ago();
	puts("stuck policy: ok");
	return 0;
}
