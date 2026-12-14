/*
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 * Host test for SM8750 s2idle IPCC doorbell draining (osfmk/arm64/sm8750_ipcc.h).
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "sm8750_ipcc.h"

struct ipcc_mock {
	uint32_t pending[8];
	uint32_t count;
	uint32_t idx;
	int wedged;
	uint32_t ops_kind[140]; /* 1 = rd, 2 = wr */
	uint32_t ops_off[140];
	uint32_t ops_val[140];
	uint32_t nops;
};

static uint32_t
mock_rd(void *ctx, uint32_t off)
{
	struct ipcc_mock *m = (struct ipcc_mock *)ctx;
	assert(off == SM8750_IPCC_RECV_ID);
	uint32_t val;
	if (m->wedged) {
		val = (2u << 16) | 1u;
	} else if (m->idx < m->count) {
		val = m->pending[m->idx];
	} else {
		val = SM8750_IPCC_NO_PENDING_IRQ;
	}
	if (m->nops < 140u) {
		m->ops_kind[m->nops] = 1u;
		m->ops_off[m->nops] = off;
		m->ops_val[m->nops] = val;
		m->nops++;
	}
	return val;
}

static void
mock_wr(void *ctx, uint32_t off, uint32_t val)
{
	struct ipcc_mock *m = (struct ipcc_mock *)ctx;
	assert(off == SM8750_IPCC_RECV_SIGNAL_CLEAR);
	if (m->nops < 140u) {
		m->ops_kind[m->nops] = 2u;
		m->ops_off[m->nops] = off;
		m->ops_val[m->nops] = val;
		m->nops++;
	}
	if (!m->wedged) {
		assert(m->idx < m->count && m->pending[m->idx] == val);
		m->idx++;
	}
}

int
main(void)
{
	/* Verify SM8750 IPCC constants against Linux sm8750.dtsi and drivers/mailbox/qcom-ipcc.c. */
	assert(SM8750_IPCC_PHYS == 0x00406000ULL);
	assert(SM8750_IPCC_SIZE == 0x1000u);
	assert(SM8750_IPCC_INTID == 261u);
	assert(SM8750_IPCC_RECV_ID == 0x10u);
	assert(SM8750_IPCC_RECV_SIGNAL_CLEAR == 0x1cu);
	assert(SM8750_IPCC_NO_PENDING_IRQ == 0xffffffffu);

	/* 1. No pending signal: 1 read, 0 writes, returns 0. */
	{
		struct ipcc_mock m;
		memset(&m, 0, sizeof(m));
		uint32_t n = sm8750_ipcc_drain_signals(mock_rd, mock_wr, &m);
		assert(n == 0u);
		assert(m.nops == 1u && m.ops_kind[0] == 1u && m.ops_off[0] == SM8750_IPCC_RECV_ID);
	}

	/* 2. Multiple pending signals (LPASS GLINK, LPASS SMP2P, AOP QMP): strict rd->wr ordering. */
	{
		struct ipcc_mock m;
		memset(&m, 0, sizeof(m));
		m.pending[0] = (2u << 16) | 1u;
		m.pending[1] = (2u << 16) | 0u;
		m.pending[2] = (8u << 16) | 1u;
		m.count = 3u;
		uint32_t n = sm8750_ipcc_drain_signals(mock_rd, mock_wr, &m);
		assert(n == 3u);
		assert(m.idx == 3u);
		/* 3 * (rd + wr) + 1 final rd returning NO_PENDING_IRQ = 7 ops */
		assert(m.nops == 7u);
		for (uint32_t i = 0u; i < 3u; i++) {
			assert(m.ops_kind[2u * i] == 1u && m.ops_off[2u * i] == SM8750_IPCC_RECV_ID);
			assert(m.ops_kind[2u * i + 1u] == 2u && m.ops_off[2u * i + 1u] == SM8750_IPCC_RECV_SIGNAL_CLEAR);
			assert(m.ops_val[2u * i] == m.pending[i] && m.ops_val[2u * i + 1u] == m.pending[i]);
		}
		assert(m.ops_kind[6] == 1u && m.ops_val[6] == SM8750_IPCC_NO_PENDING_IRQ);
	}

	/* 3. Wedged register: bounded by SM8750_IPCC_DRAIN_MAX (64). */
	{
		struct ipcc_mock m;
		memset(&m, 0, sizeof(m));
		m.wedged = 1;
		uint32_t n = sm8750_ipcc_drain_signals(mock_rd, mock_wr, &m);
		assert(n == SM8750_IPCC_DRAIN_MAX);
		assert(m.nops == 2u * SM8750_IPCC_DRAIN_MAX);
	}

	printf("kernel-ipcc-s2idle: OK\n");
	return 0;
}
