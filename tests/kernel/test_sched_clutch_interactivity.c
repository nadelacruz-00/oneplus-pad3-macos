/* SPDX-License-Identifier: APSL-2.0 */
/* The clutch interactivity arithmetic: one score point per pending interval from any (used, blocked) pair, nothing changed without
 * one, and pending intervals that saturate instead of wrapping. */
#include <assert.h>
#include <stdio.h>

#include "sched_clutch_interactivity.h"

enum { PRI = 8, WINDOW = 960000 };   /* XNU's default interactive_pri; 50 ms of 19.2 MHz ticks, the adjust threshold / 10 */

static void
test_score(void)
{
	assert(sched_clutch_score_from_pair(0, 0, PRI, 5) == 5);
	assert(sched_clutch_score_from_pair(100, 0, PRI, 5) == 0);
	assert(sched_clutch_score_from_pair(0, 100, PRI, 5) == 2 * PRI);
	assert(sched_clutch_score_from_pair(100, 100, PRI, 5) == PRI);
	assert(sched_clutch_score_from_pair(UINT64_MAX, UINT64_MAX, PRI, 0) == PRI);   /* pri * used would overflow */
}

static void
test_pending_adjust(void)
{
	const uint64_t pairs[][2] = {
		{1000, 0},              /* a CPU-bound group whose blocked time decayed away: stock XNU made this (0, 0) */
		{0, 0},                 /* no history: starts from the previous score */
		{5000000, 300000},
		{300000, 5000000},
		{4800000, 4800000},
		{10, 3},                /* below the minimum window */
	};
	for (unsigned i = 0; i < sizeof(pairs) / sizeof(pairs[0]); i++) {
		for (unsigned pending = 1; pending <= 2 * PRI + 1; pending++) {
			uint64_t used = pairs[i][0], blocked = pairs[i][1];
			const unsigned before = sched_clutch_score_from_pair(used, blocked, PRI, 3);
			sched_clutch_cpu_pending_adjust(&used, &blocked, (uint8_t)pending, PRI, 3, WINDOW);
			const unsigned want = before + pending > 2 * PRI ? 2 * PRI : before + pending;
			assert(sched_clutch_score_from_pair(used, blocked, PRI, 3) == want);
			assert(used + blocked >= WINDOW);
		}
	}
	uint64_t used = 1000, blocked = 0;
	sched_clutch_cpu_pending_adjust(&used, &blocked, 0, PRI, 3, WINDOW);
	assert(used == 1000 && blocked == 0);
}

static void
test_pending_intervals(void)
{
	assert(sched_clutch_pending_intervals(9, 10) == 0);
	assert(sched_clutch_pending_intervals(35, 10) == 3);
	assert(sched_clutch_pending_intervals(2550, 10) == 255);
	assert(sched_clutch_pending_intervals(2560, 10) == 255);   /* truncated to uint8_t this was 0 */
	assert(sched_clutch_pending_intervals(UINT64_MAX, 1) == 255);
	assert(sched_clutch_pending_intervals(100, 0) == 0);
}

int
main(void)
{
	test_score();
	test_pending_adjust();
	test_pending_intervals();
	printf("kernel-sched-clutch-interactivity: all tests passed\n");
	return 0;
}
