// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host test for PMIC RTC carry validation across bounded retries (sm8750_rtc.h).

#include <assert.h>
#include <stdint.h>
#include <string.h>

#include "sm8750_rtc.h"

struct mock_step {
	int rc;
	uint8_t reg;
	unsigned n;
	uint8_t data[4];
};

struct mock_rtc {
	const struct mock_step *steps;
	unsigned count;
	unsigned index;
};

static int
mock_read(void *ctx, uint8_t reg, uint8_t *value, unsigned n)
{
	struct mock_rtc *m = (struct mock_rtc *)ctx;
	assert(m->index < m->count);
	const struct mock_step *s = &m->steps[m->index++];
	assert(s->reg == reg);
	assert(s->n == n);
	if (s->rc != 0) {
		return s->rc;
	}
	memcpy(value, s->data, n);
	return 0;
}

int
main(void)
{
	/* 1. Steady read succeeds on first attempt. */
	{
		const struct mock_step steps[] = {
			{0, SM8750_RTC_RDATA, 4, {0x10, 0x20, 0x30, 0x40}},
			{0, SM8750_RTC_RDATA, 1, {0x10, 0, 0, 0}},
		};
		struct mock_rtc m = {steps, 2, 0};
		uint32_t out = 0;
		assert(sm8750_rtc_read_count(mock_read, &m, &out) == 0);
		assert(out == 0x40302010u);
		assert(m.index == 2);
	}

	/* 2. Carry tear on attempt 1, clean on attempt 2. */
	{
		const struct mock_step steps[] = {
			{0, SM8750_RTC_RDATA, 4, {0xff, 0x00, 0x00, 0x00}},
			{0, SM8750_RTC_RDATA, 1, {0x00, 0, 0, 0}},
			{0, SM8750_RTC_RDATA, 4, {0x00, 0x01, 0x00, 0x00}},
			{0, SM8750_RTC_RDATA, 1, {0x00, 0, 0, 0}},
		};
		struct mock_rtc m = {steps, 4, 0};
		uint32_t out = 0;
		assert(sm8750_rtc_read_count(mock_read, &m, &out) == 0);
		assert(out == 0x00000100u);
		assert(m.index == 4);
	}

	/* 3. Carry tears on attempts 1 and 2, clean on attempt 3. */
	{
		const struct mock_step steps[] = {
			{0, SM8750_RTC_RDATA, 4, {0xff, 0x00, 0x00, 0x00}},
			{0, SM8750_RTC_RDATA, 1, {0x00, 0, 0, 0}},
			{0, SM8750_RTC_RDATA, 4, {0xff, 0x01, 0x00, 0x00}},
			{0, SM8750_RTC_RDATA, 1, {0x00, 0, 0, 0}},
			{0, SM8750_RTC_RDATA, 4, {0x01, 0x02, 0x00, 0x00}},
			{0, SM8750_RTC_RDATA, 1, {0x01, 0, 0, 0}},
		};
		struct mock_rtc m = {steps, 6, 0};
		uint32_t out = 0;
		assert(sm8750_rtc_read_count(mock_read, &m, &out) == 0);
		assert(out == 0x00000201u);
		assert(m.index == 6);
	}

	/* 4. Persistent tear across all 3 attempts fails without clobbering *count. */
	{
		const struct mock_step steps[] = {
			{0, SM8750_RTC_RDATA, 4, {0xff, 0x00, 0x00, 0x00}},
			{0, SM8750_RTC_RDATA, 1, {0x00, 0, 0, 0}},
			{0, SM8750_RTC_RDATA, 4, {0xff, 0x01, 0x00, 0x00}},
			{0, SM8750_RTC_RDATA, 1, {0x00, 0, 0, 0}},
			{0, SM8750_RTC_RDATA, 4, {0xff, 0x02, 0x00, 0x00}},
			{0, SM8750_RTC_RDATA, 1, {0x00, 0, 0, 0}},
		};
		struct mock_rtc m = {steps, 6, 0};
		uint32_t out = 0xdeadbeefu;
		assert(sm8750_rtc_read_count(mock_read, &m, &out) == -1);
		assert(out == 0xdeadbeefu);
		assert(m.index == 6);
	}

	/* 5. I/O error and NULL argument guards. */
	{
		const struct mock_step steps[] = {
			{-1, SM8750_RTC_RDATA, 4, {0, 0, 0, 0}},
		};
		struct mock_rtc m = {steps, 1, 0};
		uint32_t out = 0x12345678u;
		assert(sm8750_rtc_read_count(mock_read, &m, &out) == -1);
		assert(out == 0x12345678u);
		assert(sm8750_rtc_read_count(NULL, &m, &out) == -1);
		assert(sm8750_rtc_read_count(mock_read, &m, NULL) == -1);
	}

	return 0;
}
