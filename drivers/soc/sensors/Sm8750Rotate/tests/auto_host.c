// SPDX-License-Identifier: BSD-2-Clause-Patent
// Copyright (c) 2026, Leo Zhang. All rights reserved.
// Host tests of Sm8750Rotate's portable C (docs/drivers/sensors.md section 5a), synthetic inputs only, ASan/UBSan:
//   touch    TouchRotation.h: which rotations are taken
//   rotate   AutoRotate.c over SensorsPolicy's ps_rotation_step: settle and interval, the cover (0 once when it is attached),
//            contact bounce, confirmation by reading back, refusal and backoff, giving up,
//            rotations made by hand, the user's lock, observing only, touch retries, deadlines
//   stream   (stream_tests.h) AutoStream.c, the sensor streams' off/on lifecycle
#include "check.h"
#include "TouchRotation.h"
#include "AutoRotate.h"
#include "stream_tests.h"

static void test_touch(void)
{
    CHECK(pat_valid(270) && !pat_valid(360) && !pat_valid(1));
    PatRotation r = {0};
    CHECK(pat_request(&r, 90) && r.requested == 90);
    CHECK(!pat_request(&r, 45) && r.requested == 90);
    printf("PASS touch: the four rotations, no other\n");
}

static ParAgent a;

static ParDecision at(uint64_t t)
{
    return par_step(&a, t, 1);
}

// The agent, its display at 0, the cover detached, the top edge up; touch told 0.
static void start(const ParConfig *c)
{
    par_init(&a, c);
    CHECK(at(0).apply == -1);                        // nothing shown yet: nothing is decided
    par_observed(&a, 0, 0);
    par_cover(&a, PAR_COVER_DETACHED);
    par_edge(&a, PS_EDGE_TOP, 0);
    const ParDecision d = at(10);
    CHECK(d.apply == -1 && d.touch == 0);
    par_touch_done(&a, 0, 1, 10);
    CHECK(a.manual_changes == 0);
}

// The tablet turned to edge at t: the rotation after the settle time, read back 100 ms later; touch told.
static void turn(int edge, uint64_t t, int degrees)
{
    par_edge(&a, edge, t);
    CHECK(at(t).apply == -1);
    CHECK(par_deadline(&a, t) == t + 600);
    CHECK(at(t + 599).apply == -1);
    const ParDecision d = at(t + 600);
    CHECK(d.apply == degrees && d.want == degrees);
    par_applied(&a, degrees, 1, t + 600);
    CHECK(at(t + 650).apply == -1);
    par_observed(&a, degrees, t + 700);
    const ParDecision e = at(t + 700);
    CHECK(e.apply == -1 && e.touch == degrees);
    par_touch_done(&a, degrees, 1, t + 700);
    CHECK(a.shown == degrees && at(t + 800).touch == -1);
}

static void test_rotate(void)
{
    ParConfig c;
    par_defaults(&c);
    CHECK(c.rot.degrees[PS_EDGE_LEFT] == 90 && c.rot.degrees[PS_EDGE_RIGHT] == 270);
    CHECK(par_edge_of_degrees(&c, 90) == PS_EDGE_LEFT && par_edge_of_degrees(&c, 180) == PS_EDGE_BOTTOM &&
          par_edge_of_degrees(&c, 45) == PS_EDGE_NONE);

    // detached: settle, apply, wait for the reading back (the old rotation read meanwhile changes nothing), confirm, touch
    start(&c);
    par_edge(&a, PS_EDGE_LEFT, 1000);
    CHECK(at(1000).apply == -1 && par_deadline(&a, 1000) == 1600);
    CHECK(at(1599).apply == -1);
    ParDecision d = at(1600);
    CHECK(d.apply == 90);
    par_applied(&a, 90, 1, 1600);
    CHECK(at(1700).apply == -1 && par_deadline(&a, 1700) == 1950);
    par_observed(&a, 0, 1800);
    CHECK(a.manual == 0 && a.asked == 90);
    par_observed(&a, 90, 1900);
    d = at(1900);
    CHECK(d.apply == -1 && d.touch == 90 && a.confirmed == 1);
    par_touch_done(&a, 90, 1, 1900);
    // laid flat: kept; then another edge settles
    par_edge(&a, PS_EDGE_NONE, 2000);
    CHECK(at(2100).apply == -1 && par_deadline(&a, 2100) == 0);
    par_edge(&a, PS_EDGE_BOTTOM, 2000);
    CHECK(at(2000).apply == -1 && at(2550).apply == -1);
    CHECK(at(2600).apply == 180);                    // 2600 - 1600 >= 1000
    par_applied(&a, 180, 1, 2600);
    par_observed(&a, 180, 2650);
    CHECK(at(2650).touch == 180);
    par_touch_done(&a, 180, 1, 2650);

    // the cover attached to a tablet that lies flat: 0 at once (the interval since the last rotation has passed)
    par_edge(&a, PS_EDGE_NONE, 5000);
    par_cover(&a, PAR_COVER_ATTACHED);
    d = at(5000);
    CHECK(d.apply == 0);
    par_applied(&a, 0, 1, 5000);
    par_observed(&a, 0, 5100);
    CHECK(at(5100).touch == 0);
    par_touch_done(&a, 0, 1, 5100);
    // 0 once: with the keyboard folded behind the tablet it stays attached, and the picture turns with the tablet
    par_edge(&a, PS_EDGE_RIGHT, 6000);
    CHECK(at(6000).apply == -1 && par_deadline(&a, 6000) == 6600 && at(6600).apply == 270);
    par_applied(&a, 270, 1, 6600);
    par_observed(&a, 270, 6700);
    par_touch_done(&a, 270, 1, 6700);
    CHECK(at(20000).apply == -1 && par_deadline(&a, 20000) == 0);
    // stood on the keyboard, the top edge is up
    par_edge(&a, PS_EDGE_TOP, 21000);
    CHECK(at(21000).apply == -1 && at(21600).apply == 0);
    par_applied(&a, 0, 1, 21600);
    par_observed(&a, 0, 21700);
    par_touch_done(&a, 0, 1, 21700);
    // taken off, and turned: nothing holds the sensor back
    par_cover(&a, PAR_COVER_DETACHED);
    par_edge(&a, PS_EDGE_LEFT, 30000);
    CHECK(at(30000).apply == -1 && at(30600).apply == 90);

    // held in portrait with the keyboard folded behind, whose contacts bounce: nothing turns, locked or not
    for (int locked = 0; locked < 2; ++locked) {
        start(&c);
        turn(PS_EDGE_LEFT, 1000, 90);
        if (locked) {
            par_edge(&a, PS_EDGE_NONE, 1800);
            par_lock(&a, 1);
        }
        for (int cover = PAR_COVER_ATTACHED; cover >= PAR_COVER_UNKNOWN; --cover) {
            par_cover(&a, cover);
            CHECK(at(3000).apply == -1);
        }
        par_cover(&a, PAR_COVER_ATTACHED);
        CHECK(at(9000).apply == -1);
    }

    // laid flat in portrait while it is put on: 0 once, after the minimum interval, unless an edge comes up before
    start(&c);
    turn(PS_EDGE_LEFT, 1000, 90);
    par_edge(&a, PS_EDGE_NONE, 1700);
    par_cover(&a, PAR_COVER_ATTACHED);
    CHECK(par_deadline(&a, 1700) == 2600 && at(2599).apply == -1);
    par_edge(&a, PS_EDGE_LEFT, 2599);
    CHECK(at(2600).apply == -1);
    par_edge(&a, PS_EDGE_NONE, 2600);
    par_cover(&a, PAR_COVER_DETACHED);
    par_cover(&a, PAR_COVER_ATTACHED);
    par_cover(&a, PAR_COVER_DETACHED);           // gone before it was applied
    CHECK(at(2600).apply == -1);
    par_cover(&a, PAR_COVER_ATTACHED);
    CHECK(at(2700).apply == 0);
    par_applied(&a, 0, 1, 2700);
    par_observed(&a, 0, 2800);
    par_touch_done(&a, 0, 1, 2800);
    for (int cover = PAR_COVER_ATTACHED; cover >= PAR_COVER_UNKNOWN; --cover) {
        par_cover(&a, cover);
        CHECK(at(2900).apply == -1);
    }
    par_edge(&a, PS_EDGE_LEFT, 3000);
    CHECK(at(3000).apply == -1 && at(3700).apply == 90);

    // refused: backoff 2, 4, 8, 16, 32, 60 s while it keeps failing; turning to another edge asks at once
    start(&c);
    par_edge(&a, PS_EDGE_LEFT, 1000);
    CHECK(at(1000).apply == -1 && at(1600).apply == 90);
    par_applied(&a, 90, 0, 1600);
    CHECK(at(1700).apply == -1 && a.retry_at == 3600 && par_deadline(&a, 1700) == 3600);
    d = at(2700);                                    // past the minimum interval, inside the backoff
    CHECK(d.apply == -1 && d.want == 90 && par_deadline(&a, 2700) == 3600);
    uint64_t t = 3600;
    for (uint32_t backoff = 4000; a.failures < 8; backoff = backoff * 2 > 60000 ? 60000 : backoff * 2) {
        CHECK(at(t).apply == 90);
        par_applied(&a, 90, 0, t);
        CHECK(a.retry_at == t + backoff);
        t = a.retry_at;
    }
    CHECK(a.refused == 8 && at(t).apply == 90);
    par_applied(&a, 90, 0, t);
    par_edge(&a, PS_EDGE_RIGHT, t + 10);
    CHECK(a.failures == 0 && at(t + 10).apply == -1 && at(t + 1010).apply == 270);
    // unconfirmed: taken but never shown -> a failure at the verify deadline, then tried again after the backoff
    start(&c);
    par_edge(&a, PS_EDGE_LEFT, 1000);
    CHECK(at(1000).apply == -1 && at(1600).apply == 90);
    par_applied(&a, 90, 1, 1600);
    CHECK(at(3599).apply == -1);
    d = at(3600);
    CHECK(d.apply == -1 && a.unconfirmed == 1 && a.retry_at == 5600 && a.asked == -1);
    CHECK(at(5600).apply == 90);

    // by hand while detached: adopted, automatic rotation waits until the tablet turns to another edge
    start(&c);
    CHECK(at(1000).apply == -1);
    par_observed(&a, 180, 2000);
    d = at(2000);
    CHECK(a.manual && d.touch == 180 && d.apply == -1);
    par_touch_done(&a, 180, 1, 2000);
    CHECK(at(10000).apply == -1 && par_deadline(&a, 10000) == 0);     // the top edge is still up: the choice holds
    par_edge(&a, PS_EDGE_TOP, 11000);
    CHECK(a.manual && at(12000).apply == -1);                         // the same edge again: still held
    par_edge(&a, PS_EDGE_RIGHT, 13000);
    CHECK(!a.manual && at(13000).apply == -1 && at(13600).apply == 270);

    // the user's lock: nothing while locked; unlocked, the settled edge applies at once
    start(&c);
    par_lock(&a, 1);
    par_edge(&a, PS_EDGE_LEFT, 1000);
    CHECK(at(1000).apply == -1 && at(5000).apply == -1 && par_deadline(&a, 5000) == 0);
    par_lock(&a, 0);
    CHECK(at(6000).apply == 90);

    // observing only (or display asleep / session off-console): wanted, not applied; once blocked, deadline drops to 0
    // so the agent does not busy-spin until an unlock/wake/console event calls par_step with can_apply=1
    start(&c);
    par_edge(&a, PS_EDGE_BOTTOM, 1000);
    CHECK(par_step(&a, 1000, 0).apply == -1 && par_deadline(&a, 1000) == 1600);
    CHECK(par_step(&a, 1599, 0).apply == -1 && par_deadline(&a, 1600) == 1600);
    d = par_step(&a, 1600, 0);
    CHECK(d.apply == -1 && d.want == 180 && par_deadline(&a, 1600) == 0 && par_deadline(&a, 1700) == 0);
    CHECK(par_step(&a, 2600, 1).apply == 180);
    // cover attached while display is asleep: once min_interval passes under can_apply=0, deadline drops to 0 and applies on wake
    start(&c);
    turn(PS_EDGE_LEFT, 1000, 90);
    par_edge(&a, PS_EDGE_NONE, 1700);
    par_cover(&a, PAR_COVER_ATTACHED);
    d = par_step(&a, 3000, 0);
    CHECK(d.apply == -1 && d.want == 0 && par_deadline(&a, 3000) == 0);
    CHECK(par_step(&a, 4000, 1).apply == 0);
    // settle_ms == 0 under can_apply == 0 still reaches d.want without dropping the first observation
    ParConfig zeroSettle = c;
    zeroSettle.rot.settle_ms = 0;
    start(&zeroSettle);
    par_edge(&a, PS_EDGE_BOTTOM, 2000);
    CHECK(par_step(&a, 2000, 0).apply == -1 && par_deadline(&a, 2000) == 2000);
    d = par_step(&a, 2000, 0);
    CHECK(d.apply == -1 && d.want == 180 && par_deadline(&a, 2000) == 0);

    // touch: refused -> told again after touch_retry_ms
    start(&c);
    turn(PS_EDGE_LEFT, 1000, 90);
    par_observed(&a, 180, 3000);
    CHECK(at(3000).touch == 180);
    par_touch_done(&a, 180, 0, 3000);
    CHECK(at(4000).touch == -1 && par_deadline(&a, 4000) == 8000 && at(8000).touch == 180);
    printf("PASS rotate: settle and interval, the cover (0 once at attach, bounce), reading back, "
           "backoff and giving up, rotations by hand, the lock, observing only, touch retries, deadlines\n");
}

int main(void)
{
    test_touch();
    test_rotate();
    stream_tests();
    printf("PASS Sm8750Rotate C host tests (%u checks)\n", checks);
    return 0;
}
