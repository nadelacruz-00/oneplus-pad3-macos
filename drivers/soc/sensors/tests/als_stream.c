// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "SensorsStream.h"
#include <assert.h>
#include <limits.h>
#include <string.h>

static uint64_t gNowMs;
static uint32_t gSentCount, gPublishes, gLastMsgId;
static uint16_t gLastTxn;
static SsOutputs gOut;

static uint32_t float_bits(float v)
{
    uint32_t bits = 0;
    memcpy(&bits, &v, sizeof bits);
    return bits;
}

static void put_u16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put_u64(uint8_t *p, uint64_t v)
{
    for (unsigned i = 0; i < 8; ++i) p[i] = (uint8_t)(v >> (8 * i));
}

static uint64_t op_now(void *ctx)
{
    (void)ctx;
    return gNowMs;
}

static int op_may(void *ctx)
{
    (void)ctx;
    return 1;
}

static int op_send(void *ctx, int stream, const uint8_t *data, uint32_t length)
{
    (void)ctx;
    assert(stream == SS_LIGHT);
    SscQmi m;
    uint32_t size = 0;
    assert(ssc_qmi_parse(data, length, &m) == 0);
    assert(m.type == SSC_QMI_REQUEST && m.message == SSC_QMI_REQ);
    const uint8_t *tlv = ssc_qmi_tlv(&m, 0x01, &size);
    assert(tlv && size >= 2);
    const uint32_t msg_len = (uint32_t)(tlv[0] | (tlv[1] << 8));
    assert(msg_len == size - 2);
    SpbIn in;
    uint32_t field = 0, wire = 0, msg_id = 0;
    spb_in(&in, tlv + 2, msg_len);
    while (spb_next(&in, &field, &wire) == 1) {
        if (field == 2) assert(spb_fixed32_value(&in, wire, &msg_id) == 0);
        else assert(spb_skip(&in, wire) == 0);
    }
    gLastTxn = m.transaction;
    gLastMsgId = msg_id;
    gSentCount++;
    return 0;
}

static void op_publish(void *ctx, const SsOutputs *out)
{
    (void)ctx;
    gOut = *out;
    gPublishes++;
}

static void deliver_response(SsEngine *e, uint16_t txn, int ok)
{
    uint8_t q[32];
    uint32_t n = 0;
    q[n++] = SSC_QMI_RESPONSE;
    put_u16(q + n, txn);
    n += 2;
    put_u16(q + n, SSC_QMI_REQ);
    n += 2;
    put_u16(q + n, 18);
    n += 2;
    q[n++] = 0x02;
    put_u16(q + n, 4);
    n += 2;
    put_u16(q + n, ok ? 0 : 1);
    n += 2;
    put_u16(q + n, ok ? 0 : 0x5a);
    n += 2;
    q[n++] = 0x10;
    put_u16(q + n, 8);
    n += 2;
    put_u64(q + n, 0x41u);
    n += 8;
    ss_receive(e, SS_LIGHT, q, n);
}

static void deliver_als_bits(SsEngine *e, const SscSuid *suid, uint32_t bits, int status)
{
    uint8_t ev_payload[32], body[128], ind[160];
    SpbOut po;
    spb_out(&po, ev_payload, sizeof ev_payload);
    spb_put_fixed32(&po, 1, bits);
    spb_put_varint(&po, 2, (uint64_t)status);
    const uint32_t ev_len = spb_done(&po);
    assert(ev_len > 0);

    SpbOut bo;
    spb_out(&bo, body, sizeof body);
    uint32_t mark = spb_open(&bo, 1);
    spb_put_fixed64(&bo, 1, suid->low);
    spb_put_fixed64(&bo, 2, suid->high);
    spb_close(&bo, mark);
    mark = spb_open(&bo, 2);
    spb_put_fixed32(&bo, 1, SSC_MSG_SENSOR_EVENT);
    spb_put_fixed64(&bo, 2, gNowMs * 19200ull);
    spb_put_bytes(&bo, 3, ev_payload, ev_len);
    spb_close(&bo, mark);
    const uint32_t body_len = spb_done(&bo);
    assert(body_len > 0);

    uint32_t n = 0;
    ind[n++] = SSC_QMI_INDICATION;
    put_u16(ind + n, 0);
    n += 2;
    put_u16(ind + n, SSC_QMI_REPORT);
    n += 2;
    put_u16(ind + n, (uint16_t)(16 + body_len));
    n += 2;
    ind[n++] = 0x01;
    put_u16(ind + n, 8);
    n += 2;
    put_u64(ind + n, 0x41u);
    n += 8;
    ind[n++] = 0x02;
    put_u16(ind + n, (uint16_t)(body_len + 2));
    n += 2;
    put_u16(ind + n, (uint16_t)body_len);
    n += 2;
    memcpy(ind + n, body, body_len);
    n += body_len;
    ss_receive(e, SS_LIGHT, ind, n);
}

static void test_lux_conversion(void)
{
    assert(ss_lux_valid(0x00000000u) && sfx_lux(0x00000000u, 1000) == 0u);
    assert(ss_lux_valid(0x80000000u) && sfx_lux(0x80000000u, 1000) == 0u);
    assert(ss_lux_valid(float_bits(0.4f)) && sfx_lux(float_bits(0.4f), 1000) == 0u);
    assert(ss_lux_valid(float_bits(0.5f)) && sfx_lux(float_bits(0.5f), 1000) == 1u);
    assert(ss_lux_valid(float_bits(291.4f)) && sfx_lux(float_bits(291.4f), 1000) == 291u);
    assert(ss_lux_valid(float_bits(291.6f)) && sfx_lux(float_bits(291.6f), 1000) == 292u);
    assert(ss_lux_valid(float_bits(15000.0f)) && sfx_lux(float_bits(15000.0f), 1000) == 15000u);
    assert(ss_lux_valid(float_bits(100000.0f)) && sfx_lux(float_bits(100000.0f), 1000) == 100000u);
    assert(ss_lux_valid(0x7f7fffffu) && sfx_lux(0x7f7fffffu, 1000) == (uint32_t)INT32_MAX);

    assert(!ss_lux_valid(float_bits(-0.001f)));
    assert(!ss_lux_valid(float_bits(-50.0f)));
    assert(!ss_lux_valid(0x7f800000u));
    assert(!ss_lux_valid(0xff800000u));
    assert(!ss_lux_valid(0x7fc00001u));
    assert(!ss_lux_valid(0x7f800001u));
}

static void test_light_gate(void)
{
    assert(!ss_light_wanted(NULL) && strcmp(ss_light_blocker(NULL), "no consumer") == 0);
    SsConditions c = {.light_consumer = 0, .display = 1, .lid = -1, .attached = 0};
    assert(!ss_light_wanted(&c) && strcmp(ss_light_blocker(&c), "no consumer") == 0);
    c.light_consumer = 1;
    assert(ss_light_wanted(&c) && ss_light_blocker(&c) == NULL);
    c.display = -1;
    assert(ss_light_wanted(&c) && ss_light_blocker(&c) == NULL);
    c.display = 0;
    assert(!ss_light_wanted(&c) && strcmp(ss_light_blocker(&c), "display off") == 0);
    c.display = 1;
    c.lid = 0;
    assert(!ss_light_wanted(&c) && strcmp(ss_light_blocker(&c), "lid closed") == 0);
}

static void test_stream_state_machine(void)
{
    static const SscSuid kAlsSuid = {0x35224c5254436162ull, 0x9b18ad21b20e5f14ull};
    static const SsOps kOps = {.now_ms = op_now, .send = op_send, .may_request = op_may, .publish = op_publish};
    SsEngine eng;
    gNowMs = 1000;
    gSentCount = gPublishes = 0;
    memset(&gOut, 0, sizeof gOut);

    ss_init(&eng, &kOps, NULL);
    ss_port_opened(&eng, SS_LIGHT);
    ss_service(&eng, SS_LIGHT, 1, 1);
    ss_sensor(&eng, SS_LIGHT, 1, &kAlsSuid, SSC_STREAM_ON_CHANGE, 0);

    ss_tick(&eng);
    assert(gSentCount == 0 && ss_idle(&eng));

    SsConditions cond = {.light_consumer = 1, .display = 1, .lid = -1, .attached = 0};
    ss_conditions(&eng, &cond);
    ss_tick(&eng);
    assert(gSentCount == 1 && gLastMsgId == SSC_MSG_ON_CHANGE_CONFIG);
    assert(!ss_idle(&eng));

    gNowMs += 20;
    deliver_response(&eng, gLastTxn, 1);
    assert(eng.light.stream.state == PAS_ON && eng.light.stream.sessions == 1);

    /* Invalid samples must not trip the session gate or publish light_valid. */
    deliver_als_bits(&eng, &kAlsSuid, 0x7fc00001u, 3);
    deliver_als_bits(&eng, &kAlsSuid, float_bits(-2.0f), 3);
    assert(eng.light.invalid == 2 && eng.ch[SS_LIGHT].dropped == 2 && gPublishes == 0 && !gOut.light_valid);

    /* 0 lux first sample in a dark room must immediately publish light_valid=1 and lux=0. */
    gNowMs += 50;
    deliver_als_bits(&eng, &kAlsSuid, 0x00000000u, 3);
    assert(gPublishes == 1 && gOut.light_valid == 1 && gOut.light_fault == 0);
    assert(gOut.lux == 0u && gOut.light_session == 1u);
    assert(gOut.changed == (SS_OUT_LIGHT_STATE | SS_OUT_LUX));

    /* Direct calibrated lux publication without custom curve clamping. */
    gNowMs += 200;
    deliver_als_bits(&eng, &kAlsSuid, float_bits(291.2f), 3);
    assert(gPublishes == 2 && gOut.lux == 291u && gOut.changed == SS_OUT_LUX);
    gNowMs += 200;
    deliver_als_bits(&eng, &kAlsSuid, float_bits(42500.0f), 3);
    assert(gPublishes == 3 && gOut.lux == 42500u && gOut.changed == SS_OUT_LUX);
    deliver_als_bits(&eng, &kAlsSuid, float_bits(42500.0f), 3);
    assert(gPublishes == 3);

    /* Display off disables the QMI stream and clears light_valid. */
    gNowMs += 100;
    cond.display = 0;
    ss_conditions(&eng, &cond);
    assert(gPublishes == 4 && gOut.light_valid == 0 && gOut.changed == SS_OUT_LIGHT_STATE);
    ss_tick(&eng);
    assert(gSentCount == 2 && gLastMsgId == SSC_MSG_DISABLE_REQ);
    deliver_als_bits(&eng, &kAlsSuid, float_bits(120.0f), 3);
    assert(gPublishes == 4);
    gNowMs += 20;
    deliver_response(&eng, gLastTxn, 1);
    assert(eng.light.stream.state == PAS_OFF && ss_idle(&eng));

    /* Display wake in the same 42500-lux room starts session 2 and publishes immediately. */
    gNowMs += 500;
    cond.display = 1;
    ss_conditions(&eng, &cond);
    ss_tick(&eng);
    assert(gSentCount == 3 && gLastMsgId == SSC_MSG_ON_CHANGE_CONFIG);
    gNowMs += 20;
    deliver_response(&eng, gLastTxn, 1);
    assert(eng.light.stream.sessions == 2u);
    deliver_als_bits(&eng, &kAlsSuid, float_bits(42500.0f), 3);
    assert(gPublishes == 5 && gOut.light_valid == 1 && gOut.light_session == 2u && gOut.lux == 42500u);
    assert(gOut.changed == (SS_OUT_LIGHT_STATE | SS_OUT_LUX));

    /* System sleep disables the stream; wake resumes session 3. */
    gNowMs += 100;
    ss_sleep(&eng, 1);
    assert(gPublishes == 6 && gOut.light_valid == 0);
    ss_tick(&eng);
    assert(gSentCount == 4 && gLastMsgId == SSC_MSG_DISABLE_REQ);
    gNowMs += 20;
    deliver_response(&eng, gLastTxn, 1);
    assert(ss_idle(&eng));
    gNowMs += 500;
    ss_sleep(&eng, 0);
    ss_tick(&eng);
    assert(gSentCount == 5 && gLastMsgId == SSC_MSG_ON_CHANGE_CONFIG);
    gNowMs += 20;
    deliver_response(&eng, gLastTxn, 1);
    assert(eng.light.stream.sessions == 3u);

    /* Repeated hub refusals back off but never end the stream; it streams once the hub takes it again. */
    ss_sleep(&eng, 1);
    ss_tick(&eng);
    deliver_response(&eng, gLastTxn, 1);
    ss_sleep(&eng, 0);
    for (unsigned attempt = 0; attempt < 6; ++attempt) {
        gNowMs += 32000;
        ss_tick(&eng);
        deliver_response(&eng, gLastTxn, 0);
    }
    assert(eng.light.stream.state == PAS_OFF && eng.light.stream.fails == 6);
    assert(gOut.light_fault == 0 && gOut.light_valid == 0);
    gNowMs += 32000;
    ss_tick(&eng);
    deliver_response(&eng, gLastTxn, 1);
    assert(eng.light.stream.state == PAS_ON && eng.light.stream.fails == 0);
}

int main(void)
{
    test_lux_conversion();
    test_light_gate();
    test_stream_state_machine();
    return 0;
}
