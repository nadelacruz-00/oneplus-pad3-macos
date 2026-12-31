// SPDX-License-Identifier: BSD-2-Clause-Patent
// Copyright (c) 2026, Leo Zhang. All rights reserved.
// Included by auto_host.c:
//   stream   AutoStream.c: one request outstanding, no nested close, the first event never dropped (also before the enable's answer),
//            readings resume after every off/on (Ubuntu v1.1.1's bug, 20 cycles), re-arm on a missing first event, timeouts and late
//            answers, the hub's error events, backoff and giving up, deadlines
#ifndef SM8750_AUTO_STREAM_TESTS_H
#define SM8750_AUTO_STREAM_TESTS_H
#include "AutoStream.h"

static PasStream st;

// What the kext does: the action the stream asks for, sent at once (the guard always gives a token here).
static int send_now(PasStream *s, uint64_t t)
{
    const int act = pas_action(s, t);
    if (act != PAS_ACT_NONE) pas_sent(s, act, t);
    return act;
}

static void test_stream(void)
{
    PasConfig c;
    pas_defaults(&c);
    // on: one request at a time; the first event marked, then used
    pas_init(&st, &c);
    CHECK(send_now(&st, 0) == PAS_ACT_NONE && pas_deadline(&st, 0) == 0);
    pas_want(&st, 1, 0);
    CHECK(send_now(&st, 0) == PAS_ACT_ENABLE && st.state == PAS_ENABLING);
    CHECK(send_now(&st, 10) == PAS_ACT_NONE && pas_deadline(&st, 10) == 2000);
    pas_response(&st, 1, 50);
    CHECK(st.state == PAS_ON && st.waiting && pas_deadline(&st, 50) == 3050);
    CHECK(pas_event(&st, 60) == PAS_EV_FIRST && pas_event(&st, 70) == PAS_EV_USE && pas_deadline(&st, 70) == 0);
    // off and on again (the v1.1.1 case): no enable while the disable is out, late samples of the old session dropped, the new
    // session's first sample marked
    pas_want(&st, 0, 100);
    CHECK(pas_event(&st, 101) == PAS_EV_DROP);              // off is wanted: not used even before the disable goes out
    CHECK(send_now(&st, 100) == PAS_ACT_DISABLE && st.state == PAS_DISABLING);
    CHECK(pas_event(&st, 110) == PAS_EV_DROP);
    pas_want(&st, 1, 120);
    CHECK(send_now(&st, 120) == PAS_ACT_NONE);
    CHECK(pas_event(&st, 130) == PAS_EV_DROP);
    pas_response(&st, 1, 150);
    CHECK(st.state == PAS_OFF && send_now(&st, 150) == PAS_ACT_ENABLE);
    pas_response(&st, 1, 200);
    CHECK(pas_event(&st, 210) == PAS_EV_FIRST && st.sessions == 2 && st.dropped == 3);

    // off and on while the enable is out: nothing more is sent (no nested close), the session's first event arrives
    pas_init(&st, &c);
    pas_want(&st, 1, 0);
    CHECK(send_now(&st, 0) == PAS_ACT_ENABLE);
    pas_want(&st, 0, 5);
    pas_want(&st, 1, 6);
    CHECK(send_now(&st, 7) == PAS_ACT_NONE);
    pas_response(&st, 1, 40);
    CHECK(send_now(&st, 41) == PAS_ACT_NONE && pas_event(&st, 50) == PAS_EV_FIRST && st.sessions == 1);
    // off while the enable is out: the disable follows its answer
    pas_init(&st, &c);
    pas_want(&st, 1, 0);
    CHECK(send_now(&st, 0) == PAS_ACT_ENABLE);
    pas_want(&st, 0, 5);
    CHECK(send_now(&st, 6) == PAS_ACT_NONE);
    pas_response(&st, 1, 40);
    CHECK(st.state == PAS_ON && pas_event(&st, 41) == PAS_EV_DROP && send_now(&st, 42) == PAS_ACT_DISABLE);
    pas_response(&st, 1, 80);
    CHECK(st.state == PAS_OFF && send_now(&st, 81) == PAS_ACT_NONE);

    // the first event before the enable's answer is the session's first, not lost; no watchdog afterwards
    pas_init(&st, &c);
    pas_want(&st, 1, 0);
    send_now(&st, 0);
    CHECK(pas_event(&st, 20) == PAS_EV_FIRST);
    pas_response(&st, 1, 30);
    CHECK(!st.waiting && pas_event(&st, 40) == PAS_EV_USE);
    pas_tick(&st, 10000);
    CHECK(st.rearmed == 0 && send_now(&st, 10000) == PAS_ACT_NONE);

    // no first event: re-armed twice (disable, enable), then it stays on quietly until the next period
    pas_init(&st, &c);
    pas_want(&st, 1, 0);
    send_now(&st, 0);
    pas_response(&st, 1, 10);
    pas_tick(&st, 3009);
    CHECK(st.rearm == 0 && send_now(&st, 3009) == PAS_ACT_NONE);
    pas_tick(&st, 3010);
    CHECK(st.rearm == 1 && st.rearmed == 1 && pas_deadline(&st, 3010) == 3010);
    CHECK(send_now(&st, 3010) == PAS_ACT_DISABLE);
    pas_response(&st, 1, 3050);
    CHECK(send_now(&st, 3050) == PAS_ACT_ENABLE && st.sessions == 2);
    pas_response(&st, 1, 3100);
    pas_tick(&st, 6100);
    CHECK(send_now(&st, 6100) == PAS_ACT_DISABLE);
    pas_response(&st, 1, 6110);
    CHECK(send_now(&st, 6110) == PAS_ACT_ENABLE && st.sessions == 3);
    pas_response(&st, 1, 6120);
    pas_tick(&st, 9120);
    CHECK(st.rearmed == 2 && st.silent == 1 && send_now(&st, 9120) == PAS_ACT_NONE && pas_deadline(&st, 9120) == 0);
    CHECK(pas_event(&st, 20000) == PAS_EV_FIRST);
    // an event that comes after the re-arm was decided cancels it
    pas_init(&st, &c);
    pas_want(&st, 1, 0);
    send_now(&st, 0);
    pas_response(&st, 1, 0);
    pas_tick(&st, 3000);
    CHECK(st.rearm == 1 && pas_event(&st, 3001) == PAS_EV_FIRST && st.rearm == 0 && send_now(&st, 3002) == PAS_ACT_NONE);

    // a request unanswered: failed, the hub's state unknown -> a disable first, after the backoff; its late answer ignored
    pas_init(&st, &c);
    pas_want(&st, 1, 0);
    send_now(&st, 0);
    pas_tick(&st, 1999);
    CHECK(st.state == PAS_ENABLING);
    pas_tick(&st, 2000);
    CHECK(st.timeouts == 1 && st.dirty && st.state == PAS_OFF && st.retry_at == 3000);
    pas_response(&st, 1, 2100);
    CHECK(st.state == PAS_OFF && send_now(&st, 2500) == PAS_ACT_NONE && pas_deadline(&st, 2500) == 3000);
    CHECK(send_now(&st, 3000) == PAS_ACT_DISABLE);
    pas_response(&st, 1, 3010);
    CHECK(!st.dirty && st.fails == 0 && send_now(&st, 3010) == PAS_ACT_ENABLE);
    pas_response(&st, 1, 3020);
    CHECK(pas_event(&st, 3030) == PAS_EV_FIRST);

    // an error event of the hub while on: a failure, its events dropped, a disable after the backoff, then a fresh session
    pas_init(&st, &c);
    pas_want(&st, 1, 0);
    send_now(&st, 0);
    pas_response(&st, 1, 10);
    CHECK(pas_event(&st, 20) == PAS_EV_FIRST);
    pas_error(&st, 30);
    CHECK(st.state == PAS_OFF && st.dirty && st.fails == 1 && st.retry_at == 1030 && pas_event(&st, 40) == PAS_EV_DROP);
    CHECK(send_now(&st, 1029) == PAS_ACT_NONE && pas_deadline(&st, 500) == 1030 && send_now(&st, 1030) == PAS_ACT_DISABLE);
    pas_response(&st, 1, 1040);
    CHECK(!st.dirty && st.state == PAS_OFF && send_now(&st, 1040) == PAS_ACT_ENABLE);
    pas_response(&st, 1, 1050);
    CHECK(pas_event(&st, 1060) == PAS_EV_FIRST && st.sessions == 2);
    // ... while the enable is out: the answer ends it, its success keeps the error's backoff, the disable follows after it
    pas_init(&st, &c);
    pas_want(&st, 1, 0);
    send_now(&st, 0);
    CHECK(pas_event(&st, 5) == PAS_EV_FIRST);
    pas_error(&st, 10);
    CHECK(st.state == PAS_ENABLING && st.outstanding == PAS_ACT_ENABLE && pas_event(&st, 15) == PAS_EV_DROP);
    pas_response(&st, 1, 20);
    CHECK(st.state == PAS_ON && st.dirty && st.fails == 1 && !st.waiting && send_now(&st, 21) == PAS_ACT_NONE);
    CHECK(send_now(&st, 1010) == PAS_ACT_DISABLE);
    pas_response(&st, 1, 1020);
    CHECK(send_now(&st, 1020) == PAS_ACT_ENABLE);
    // refused enables: backoff 1, 2, 4, 8, 16, 32, 32 s while wanted, never an end
    pas_init(&st, &c);
    pas_want(&st, 1, 0);
    uint64_t t = 0;
    for (uint32_t i = 0, backoff = 1000; i < 12; ++i, backoff = backoff * 2 > 32000 ? 32000 : backoff * 2) {
        CHECK(send_now(&st, t) == PAS_ACT_ENABLE);
        pas_response(&st, 0, t);
        CHECK(st.state == PAS_OFF && st.retry_at == t + backoff && send_now(&st, t + backoff - 1) == PAS_ACT_NONE);
        CHECK(pas_deadline(&st, t) == t + backoff);
        t = st.retry_at;
    }
    CHECK(st.errors == 12 && send_now(&st, t) == PAS_ACT_ENABLE);
    pas_response(&st, 1, t + 5);
    CHECK(st.state == PAS_ON && st.fails == 0 && pas_event(&st, t + 6) == PAS_EV_FIRST);
    // the next open asks at once, whatever failed before
    pas_init(&st, &c);
    pas_want(&st, 1, 0);
    for (unsigned i = 0; i < 6; ++i) {
        send_now(&st, st.retry_at);
        pas_response(&st, 0, st.retry_at);
    }
    t = st.retry_at - 1;
    pas_want(&st, 0, t);
    pas_want(&st, 1, t);
    CHECK(send_now(&st, t) == PAS_ACT_ENABLE);
    pas_response(&st, 1, t + 1);
    CHECK(st.state == PAS_ON);

    // 20 off/on cycles (the tablet test on the host): every session's readings resume, each first sample marked
    pas_init(&st, &c);
    t = 0;
    for (unsigned cycle = 0; cycle < 20; ++cycle) {
        pas_want(&st, 1, t);
        CHECK(send_now(&st, t) == PAS_ACT_ENABLE);
        pas_response(&st, 1, t + 20);
        CHECK(pas_event(&st, t + 30) == PAS_EV_FIRST && pas_event(&st, t + 40) == PAS_EV_USE);
        pas_want(&st, 0, t + 50);
        if (cycle % 2) pas_want(&st, 1, t + 51), pas_want(&st, 0, t + 52);   // a flicker of the conditions
        CHECK(send_now(&st, t + 60) == PAS_ACT_DISABLE);
        pas_response(&st, 1, t + 70);
        CHECK(st.state == PAS_OFF);
        t += 1000;
    }
    CHECK(st.sessions == 20 && st.errors == 0 && st.rearmed == 0);
    CHECK(!strcmp(pas_state_name(PAS_DISABLING), "disabling") && !strcmp(pas_action_name(PAS_ACT_ENABLE), "enable"));
    printf("PASS stream: one request at a time, no nested close, first events kept, 20 off/on cycles resume, re-arm, timeouts, "
           "error events, backoff and failure\n");
}

static void stream_tests(void)
{
    test_stream();
}
#endif
