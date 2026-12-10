// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host test for the reset cause's policy (piano_reset_cause.h): which cause a later reset path writes over, the byte it shares with
// the wake reason, and the text the next boot logs.

#include <assert.h>
#include <stdint.h>
#include <string.h>

#include "piano_reset_cause.h"

// The cause as a boot sees it: NONE at its start, then each reset path in turn (piano_reset_cause_set, bit 7 included).
static uint8_t
run(const uint8_t *causes, unsigned n)
{
	uint8_t now = PIANO_RESET_NONE;
	bool orderly = false;
	for (unsigned i = 0; i < n; i++) {
		orderly |= causes[i] == PIANO_RESET_RESTART || causes[i] == PIANO_RESET_POWER_OFF;
		const uint8_t value = piano_reset_cause_value(causes[i], orderly);
		if (piano_reset_cause_replaces(value, now)) {
			now = value;
		}
	}
	return now;
}

int
main(void)
{
	const uint8_t all[] = {PIANO_RESET_RESTART, PIANO_RESET_POWER_OFF, PIANO_RESET_TIMED, PIANO_RESET_GUARD,
		               PIANO_RESET_GUARD_CPU, PIANO_RESET_GUARD_HALT, PIANO_RESET_PANIC};
	/* Every cause replaces NONE and keeps to the high half; NONE is never written over a cause. */
	for (unsigned i = 0; i < sizeof all; i++) {
		assert(piano_reset_cause_replaces(all[i], PIANO_RESET_NONE));
		assert(!piano_reset_cause_replaces(all[i], all[i]));
		assert((all[i] & ~PIANO_RESET_MASK) == 0 && (piano_reset_cause_value(all[i], true) & ~PIANO_RESET_MASK) == 0);
		assert(strcmp(piano_reset_cause_text(all[i]), "an unknown value") != 0);
	}
	assert(!piano_reset_cause_replaces(PIANO_RESET_NONE, PIANO_RESET_NONE));
	assert(!piano_reset_cause_replaces(PIANO_RESET_NONE, PIANO_RESET_RESTART));

	/* reboot(2) then PE_halt_restart: the restart stays. */
	const uint8_t restart[] = {PIANO_RESET_RESTART, PIANO_RESET_RESTART};
	assert(run(restart, 2) == PIANO_RESET_RESTART);
	/* A panic during a restart, and the panic restart's PE_halt_restart after it: the panic stays, with bit 7. */
	const uint8_t panic_in_restart[] = {PIANO_RESET_RESTART, PIANO_RESET_PANIC, PIANO_RESET_RESTART};
	assert(run(panic_in_restart, 3) == 0xf0);
	/* A panic outside any shutdown, then its own restart: 0x70. */
	const uint8_t panic_alone[] = {PIANO_RESET_PANIC, PIANO_RESET_RESTART};
	assert(run(panic_alone, 2) == PIANO_RESET_PANIC);
	/* The guard ends a restart that hung: the guard's reset, with bit 7. */
	const uint8_t hung[] = {PIANO_RESET_RESTART, PIANO_RESET_GUARD_HALT};
	assert(run(hung, 2) == (PIANO_RESET_GUARD_HALT | PIANO_RESET_ORDERLY));
	/* The timed reset and the guard rank alike: the later one is what the next boot reads. */
	const uint8_t timed_guard[] = {PIANO_RESET_TIMED, PIANO_RESET_GUARD_CPU};
	assert(run(timed_guard, 2) == PIANO_RESET_GUARD_CPU);
	/* An orderly restart never writes over a guard's or a panic's cause. */
	const uint8_t guard_then_restart[] = {PIANO_RESET_GUARD, PIANO_RESET_RESTART};
	assert(run(guard_then_restart, 2) == PIANO_RESET_GUARD);

	/* The shared byte: a cause leaves the wake reason (low half) alone, and the wake reason fits under the cause. */
	assert(piano_reset_cause_merge(0x09, PIANO_RESET_PANIC) == 0x79);
	assert(piano_reset_cause_merge(0xf3, PIANO_RESET_NONE) == 0x03);
	assert(piano_reset_cause_merge(0x15, PIANO_RESET_RESTART | 0x0f) == 0x15);

	/* The texts the boot logs, read from the byte with the wake reason in it. */
	assert(strstr(piano_reset_cause_text(PIANO_RESET_NONE), "no kernel path made") != NULL);
	assert(!strcmp(piano_reset_cause_text(0x79), "a kernel panic"));
	assert(!strcmp(piano_reset_cause_text(0x12), "an orderly restart"));
	/* Bit 7 names the shutdown; it rides only on the causes past one. */
	assert(!strcmp(piano_reset_cause_text(0xf0), "a kernel panic") &&
	    !strcmp(piano_reset_cause_during(0xf0), " during an orderly restart or power-off"));
	assert(!strcmp(piano_reset_cause_during(PIANO_RESET_PANIC), "") && !strcmp(piano_reset_cause_during(PIANO_RESET_RESTART), ""));
	assert(piano_reset_cause_rank(0x90) == -1 && piano_reset_cause_rank(0x80) == -1 &&
	    !strcmp(piano_reset_cause_text(0x90), "an unknown value"));
	assert(piano_reset_cause_value(PIANO_RESET_RESTART, true) == PIANO_RESET_RESTART);
	return 0;
}
