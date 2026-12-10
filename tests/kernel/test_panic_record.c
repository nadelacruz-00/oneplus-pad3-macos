// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host test for the panic string kept across the reset (piano_panic_record.h): the record's layout and CRC, the complemented
// copies and the vote that restores the record from copies a reset decayed, and the retention figures the next boot reports.

#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "piano_panic_record.h"

static uint8_t area[PIANO_PANIC_AREA];

// What a reset leaves of AREA's first N bytes: each 1 bit read as 0 with probability LOSS, each 0 bit read as 1 with GAIN
// (per cent; cells that decay toward 1 are the same with the two swapped).
static void
decay(size_t n, unsigned loss, unsigned gain)
{
	for (size_t i = 0; i < n * 8; i++) {
		const uint8_t bit = (uint8_t)(1u << (i % 8));
		if (area[i / 8] & bit ? (unsigned)(rand() % 100) < loss : (unsigned)(rand() % 100) < gain) {
			area[i / 8] ^= bit;
		}
	}
}

// The boot's clearing: a record of zeros and the canary.
static void
clear(void)
{
	const struct piano_panic_record zero = {0};
	piano_panic_record_store(area, &zero);
	for (uint32_t i = 0; i < PIANO_PANIC_CANARY_BYTES; i++) {
		area[PIANO_PANIC_CANARY_AT + i] = i < PIANO_PANIC_CANARY_BYTES / 2 ? 0xff : 0x00;
	}
}

int
main(void)
{
	/* The CRC is zlib's, so a host reader checks a record with zlib.crc32. */
	assert(piano_panic_crc32((const uint8_t *)"123456789", 9) == 0xcbf43926u);

	const char *text = "piano-panic-test: a deliberate panic from machdep.piano_panic_test";
	struct piano_panic_record rec, got;
	uint32_t undecided = 99;
	piano_panic_record_fill(&rec, 3, 0xfffffe0012345678ull, 0x10000000ull, text, strlen(text));
	assert(rec.magic == PIANO_PANIC_MAGIC && rec.len == strlen(text) && !strcmp(rec.text, text));

	/* Odd copies are complemented; intact copies vote the record with nothing undecided. */
	piano_panic_record_store(area, &rec);
	assert(area[0] == 'P' && area[256] == (uint8_t)~'P');
	assert(piano_panic_record_vote(area, &got, &undecided) && undecided == 0 && !memcmp(&got, &rec, sizeof(rec)));

	/* A reset that loses 40 % of the 1 bits and sets 1 % of the 0 bits: a plain majority of identical copies would lose most
	 * 1 bits of the magic; the complemented copies restore the record. The same with the cells decaying toward 1. */
	srand(1);
	for (int round = 0; round < 20; round++) {
		piano_panic_record_store(area, &rec);
		decay(PIANO_PANIC_COPIES * sizeof(rec), round & 1 ? 1 : 40, round & 1 ? 40 : 1);
		assert(piano_panic_record_vote(area, &got, &undecided) && !strcmp(got.text, text) && got.cpu == 3 &&
		    got.caller == 0xfffffe0012345678ull && got.caller - got.slide == 0xfffffe0002345678ull);
	}
	/* Even 70 % lost leaves a readable text in most rounds. */
	unsigned intact = 0;
	for (int round = 0; round < 20; round++) {
		piano_panic_record_store(area, &rec);
		decay(PIANO_PANIC_COPIES * sizeof(rec), 70, 1);
		intact += piano_panic_record_vote(area, &got, &undecided);
	}
	assert(intact >= 15);

	/* A bit split evenly is undecided and reads 0; the CRC says the record is damaged, the text still reads. */
	piano_panic_record_store(area, &rec);
	const size_t at = offsetof(struct piano_panic_record, text);
	for (unsigned c = 0; c < PIANO_PANIC_COPIES / 2; c++) {
		area[c * sizeof(rec) + at] ^= 0x10;   /* half the copies now say '`' for 'p' */
	}
	assert(!piano_panic_record_vote(area, &got, &undecided) && got.magic == PIANO_PANIC_MAGIC && undecided == 1 &&
	    got.text[0] == '`' && !strcmp(got.text + 1, text + 1));

	/* The console copies: complemented alike, a 16-copy vote. */
	uint8_t copies[16 * 16], voted[16];
	for (unsigned c = 0; c < 16; c++) {
		for (unsigned i = 0; i < 16; i++) {
			copies[16 * c + i] = piano_panic_encode(c, (uint8_t)"UFS stopped\npanic"[i]);
		}
	}
	assert(piano_panic_vote(copies, 16, 16, 16, voted) == 0 && !memcmp(voted, "UFS stopped\npanic", 16));

	/* The layout: records, canary, console copies, inside Linux's ramoops zone 1 past its header. */
	assert(PIANO_PANIC_CANARY_AT == PIANO_PANIC_COPIES * sizeof(struct piano_panic_record));
	assert(PIANO_PANIC_CONSOLE_AT == PIANO_PANIC_CANARY_AT + PIANO_PANIC_CANARY_BYTES && PIANO_PANIC_AREA == 0x1f800);

	/* The boot's clearing reads as no record; across a reset that kept everything the figures are exact, and a record written
	 * shows as 1 bits in the plain copies. */
	memset(area, 0xa5, sizeof(area));
	clear();
	assert(!piano_panic_record_vote(area, &got, &undecided) && got.magic != PIANO_PANIC_MAGIC && undecided == 0);
	struct piano_panic_retention kept;
	piano_panic_retention(area, &kept);
	assert(kept.ones_kept == kept.ones && kept.ones == 8192 && kept.zeros_set == 0 && kept.plain_ones == 0 &&
	    kept.complement_ones == kept.copy_bits && kept.copy_bits == 65536);
	decay(PIANO_PANIC_AREA, 30, 1);
	piano_panic_retention(area, &kept);
	assert(kept.ones_kept > 8192 * 60 / 100 && kept.ones_kept < 8192 * 80 / 100 && kept.zeros_set < 8192 * 3 / 100);
	assert(kept.plain_ones < 65536 * 3 / 100);
	piano_panic_record_store(area, &rec);
	piano_panic_retention(area, &kept);
	assert(kept.plain_ones > 1000);

	/* A text too long is cut and terminated. */
	char longtext[400];
	memset(longtext, 'x', sizeof(longtext));
	piano_panic_record_fill(&rec, 0, 0, 0, longtext, sizeof(longtext));
	assert(rec.len == PIANO_PANIC_TEXT - 1 && rec.text[PIANO_PANIC_TEXT - 1] == 0);
	return 0;
}
