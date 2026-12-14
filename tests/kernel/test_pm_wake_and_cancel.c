/* SPDX-License-Identifier: APSL-2.0 */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "sm8750_pm_policy.h"
#include "sm8750_s2idle_policy.h"

static void
test_pon_known_and_kbd_latch_wake(void)
{
	struct sm8750_pm_wake b;

	/* 1. Missing PON observer (pon_present=false): power and volume-down disarmed. */
	sm8750_pm_wake_arm(&b, SM8750_SRC_POWER | SM8750_SRC_VOLUME_DOWN, false, false, 0u,
	    true, 1u, true, 0u, false, 0u);
	assert(b.src == 0u);

	/* 2. Present PON with failed baseline read (pon_ok=false): stays armed, first good sample sets baseline without waking. */
	sm8750_pm_wake_arm(&b, SM8750_SRC_POWER | SM8750_SRC_VOLUME_DOWN, true, false, 0u,
	    true, 1u, true, 0u, false, 0u);
	assert(!b.pon_known && b.src == (SM8750_SRC_POWER | SM8750_SRC_VOLUME_DOWN));
	assert(sm8750_pm_wake_check(&b, false, 0xc0u, 0u, 0u, false, 0u) == 0 && !b.pon_known);
	assert(sm8750_pm_wake_check(&b, true, 0xc0u, 0u, 0u, false, 0u) == 0 && b.pon_known);
	assert(sm8750_pm_wake_check(&b, true, 0xc0u, 0u, 0u, false, 0u) == 0);
	assert(sm8750_pm_wake_check(&b, true, 0u, 0u, 0u, false, 0u) == 0);
	assert(sm8750_pm_wake_check(&b, true, 0x80u, 0u, 0u, false, 0u) == SM8750_PM_WAKE_POWER_KEY);

	/* 3. Keyboard wake stays armed when cover open and RAW_STATUS set; firmware clears latch externally. */
	sm8750_pm_wake_arm(&b, SM8750_SRC_KEYBOARD, true, true, 0u,
	    true, 1u, true, SM8750_TLMM_RAW_STATUS, false, 0u);
	assert((b.src & SM8750_SRC_KEYBOARD) != 0u);
	assert(sm8750_pm_wake_check(&b, true, 0u, 1u, 1u, false, 0u) == SM8750_PM_WAKE_KEYBOARD);
}

static void
test_lid_reopen_cancel_and_consume(void)
{
	struct sm8750_cancel c;
	memset(&c, 0, sizeof(c));

	/* 1. Lid sleep reopened while window open cancels EVEN when optional driver veto is off. */
	sm8750_cancel_open(&c, 1u, true, true);
	sm8750_cancel_lid_opened(&c);
	assert(sm8750_cancel_pending(&c));
	assert(strcmp(c.who, "lid") == 0);
	assert(sm8750_cancel_consume(&c, false) && c.window == SM8750_WINDOW_SHUT && c.total == 1u);
	assert(!sm8750_cancel_consume(&c, true) && c.total == 1u);
	sm8750_cancel_close(&c);

	/* 2. Non-lid sleep is NOT cancelled by lid reopen. */
	sm8750_cancel_open(&c, 2u, true, false);
	sm8750_cancel_lid_opened(&c);
	assert(!sm8750_cancel_pending(&c));
	assert(!sm8750_cancel_consume(&c, false) && c.window == SM8750_WINDOW_OPEN);
	assert(!sm8750_cancel_consume(&c, true) && c.window == SM8750_WINDOW_SHUT && c.total == 1u);
	sm8750_cancel_close(&c);

	/* 3. Driver veto during park is consumed only at freeze boundary. */
	sm8750_cancel_open(&c, 3u, true, false);
	assert(!sm8750_cancel_consume(&c, false) && c.window == SM8750_WINDOW_OPEN);
	assert(sm8750_cancel_request(&c, true, "Sm8750Gpu", "busy") == SM8750_CANCEL_TAKEN);
	assert(sm8750_cancel_pending(&c));
	assert(sm8750_cancel_consume(&c, true) && c.window == SM8750_WINDOW_SHUT && c.total == 2u);
	assert(!sm8750_cancel_consume(&c, true) && c.total == 2u);
	sm8750_cancel_close(&c);
}

/* The suspend's RTC alarm: the 10 s feed while the watchdog is on, the final wake of sm8750-sleep-max first if sooner. */
static void
test_rtc_feed_and_final_wake(void)
{
	/* sm8750-sleep-max=60 from second 1000, the watchdog on: feeds at 1010..1050, then the final wake at 1060. */
	assert(sm8750_s2idle_rtc_target(1000u, 1060u, true, 10u) == 1010u);
	assert(sm8750_s2idle_rtc_target(1055u, 1060u, true, 10u) == 1060u);
	assert(sm8750_s2idle_rtc_is_feed(1010u, 1060u, true));
	assert(!sm8750_s2idle_rtc_is_feed(1060u, 1060u, true));
	assert(!sm8750_s2idle_rtc_is_feed(1061u, 1060u, true));
	/* No sm8750-sleep-max (the installed system): feeds only, never a final wake. */
	assert(sm8750_s2idle_rtc_target(1000u, 0u, true, 10u) == 1010u);
	assert(sm8750_s2idle_rtc_is_feed(5000u, 0u, true));
	/* The watchdog off: the final wake only, or nothing to arm. */
	assert(sm8750_s2idle_rtc_target(1000u, 1060u, false, 10u) == 1060u);
	assert(sm8750_s2idle_rtc_target(1000u, 0u, false, 10u) == 0u);
	assert(!sm8750_s2idle_rtc_is_feed(1010u, 1060u, false));
}

int
main(void)
{
	test_pon_known_and_kbd_latch_wake();
	test_lid_reopen_cancel_and_consume();
	test_rtc_feed_and_final_wake();
	puts("test_pm_wake_and_cancel: OK");
	return 0;
}
