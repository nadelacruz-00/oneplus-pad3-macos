// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host test for the reset cause's policy (erhai_reset_cause.h): which cause a later reset path writes over, the byte it shares with
// the wake reason, and the text the next boot logs.

#include <assert.h>
#include <stdint.h>
#include <string.h>

#include "erhai_reset_cause.h"

// The cause as a boot sees it: NONE at its start, then each reset path in turn (erhai_reset_cause_set, bit 7 included).
static uint8_t
run(const uint8_t *causes, unsigned n)
{
	uint8_t now = ERHAI_RESET_NONE;
	bool orderly = false;
	for (unsigned i = 0; i < n; i++) {
		orderly |= causes[i] == ERHAI_RESET_RESTART || causes[i] == ERHAI_RESET_POWER_OFF;
		const uint8_t value = erhai_reset_cause_value(causes[i], orderly);
		if (erhai_reset_cause_replaces(value, now)) {
			now = value;
		}
	}
	return now;
}

int
main(void)
{
	const uint8_t all[] = {ERHAI_RESET_RESTART, ERHAI_RESET_POWER_OFF, ERHAI_RESET_TIMED, ERHAI_RESET_GUARD,
		               ERHAI_RESET_GUARD_CPU, ERHAI_RESET_GUARD_HALT, ERHAI_RESET_PANIC};
	/* Every cause replaces NONE and keeps to the high half; NONE is never written over a cause. */
	for (unsigned i = 0; i < sizeof all; i++) {
		assert(erhai_reset_cause_replaces(all[i], ERHAI_RESET_NONE));
		assert(!erhai_reset_cause_replaces(all[i], all[i]));
		assert((all[i] & ~ERHAI_RESET_MASK) == 0 && (erhai_reset_cause_value(all[i], true) & ~ERHAI_RESET_MASK) == 0);
		assert(strcmp(erhai_reset_cause_text(all[i]), "an unknown value") != 0);
	}
	assert(!erhai_reset_cause_replaces(ERHAI_RESET_NONE, ERHAI_RESET_NONE));
	assert(!erhai_reset_cause_replaces(ERHAI_RESET_NONE, ERHAI_RESET_RESTART));

	/* reboot(2) then PE_halt_restart: the restart stays. */
	const uint8_t restart[] = {ERHAI_RESET_RESTART, ERHAI_RESET_RESTART};
	assert(run(restart, 2) == ERHAI_RESET_RESTART);
	/* A panic during a restart, and the panic restart's PE_halt_restart after it: the panic stays, with bit 7. */
	const uint8_t panic_in_restart[] = {ERHAI_RESET_RESTART, ERHAI_RESET_PANIC, ERHAI_RESET_RESTART};
	assert(run(panic_in_restart, 3) == 0xf0);
	/* A panic outside any shutdown, then its own restart: 0x70. */
	const uint8_t panic_alone[] = {ERHAI_RESET_PANIC, ERHAI_RESET_RESTART};
	assert(run(panic_alone, 2) == ERHAI_RESET_PANIC);
	/* The guard ends a restart that hung: the guard's reset, with bit 7. */
	const uint8_t hung[] = {ERHAI_RESET_RESTART, ERHAI_RESET_GUARD_HALT};
	assert(run(hung, 2) == (ERHAI_RESET_GUARD_HALT | ERHAI_RESET_ORDERLY));
	/* The timed reset and the guard rank alike: the later one is what the next boot reads. */
	const uint8_t timed_guard[] = {ERHAI_RESET_TIMED, ERHAI_RESET_GUARD_CPU};
	assert(run(timed_guard, 2) == ERHAI_RESET_GUARD_CPU);
	/* An orderly restart never writes over a guard's or a panic's cause. */
	const uint8_t guard_then_restart[] = {ERHAI_RESET_GUARD, ERHAI_RESET_RESTART};
	assert(run(guard_then_restart, 2) == ERHAI_RESET_GUARD);

	/* The shared byte: a cause leaves the wake reason (low half) alone, and the wake reason fits under the cause. */
	assert(erhai_reset_cause_merge(0x09, ERHAI_RESET_PANIC) == 0x79);
	assert(erhai_reset_cause_merge(0xf3, ERHAI_RESET_NONE) == 0x03);
	assert(erhai_reset_cause_merge(0x15, ERHAI_RESET_RESTART | 0x0f) == 0x15);

	/* The texts the boot logs, read from the byte with the wake reason in it. */
	assert(strstr(erhai_reset_cause_text(ERHAI_RESET_NONE), "no kernel path made") != NULL);
	assert(!strcmp(erhai_reset_cause_text(0x79), "a kernel panic"));
	assert(!strcmp(erhai_reset_cause_text(0x12), "an orderly restart"));
	/* Bit 7 names the shutdown; it rides only on the causes past one. */
	assert(!strcmp(erhai_reset_cause_text(0xf0), "a kernel panic") &&
	    !strcmp(erhai_reset_cause_during(0xf0), " during an orderly restart or power-off"));
	assert(!strcmp(erhai_reset_cause_during(ERHAI_RESET_PANIC), "") && !strcmp(erhai_reset_cause_during(ERHAI_RESET_RESTART), ""));
	assert(erhai_reset_cause_rank(0x90) == -1 && erhai_reset_cause_rank(0x80) == -1 &&
	    !strcmp(erhai_reset_cause_text(0x90), "an unknown value"));
	assert(erhai_reset_cause_value(ERHAI_RESET_RESTART, true) == ERHAI_RESET_RESTART);
	return 0;
}
