/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* SPI mode 0 bytes over GPIO, for a touch controller. Header only, C and C++, no C library.
 * The including file provides struct touch_spi and the functions declared first: TouchSpiTlmm.h does for the TLMM, a model does
 * in the host tests. */
#ifndef SM8750_TOUCH_SPI_TIMING_H
#define SM8750_TOUCH_SPI_TIMING_H
#include <stdint.h>

struct touch_spi;
enum touch_spi_pin { TOUCH_SPI_MISO, TOUCH_SPI_MOSI, TOUCH_SPI_CLK, TOUCH_SPI_CS };

static inline void touch_spi_set(struct touch_spi *spi, enum touch_spi_pin pin, int high);
/* The pin's input register: bit 0 is the level. */
static inline uint32_t touch_spi_get(struct touch_spi *spi, enum touch_spi_pin pin);
/* Every write so far has reached the pins. */
static inline void touch_spi_barrier(struct touch_spi *spi);
/* One half cycle: after the last write has reached the pins, after it was only queued, after the load that returned sample. */
static inline void touch_spi_pace(struct touch_spi *spi);
static inline void touch_spi_pace_queued(struct touch_spi *spi);
static inline void touch_spi_pace_loaded(struct touch_spi *spi, uint32_t sample);
static inline void touch_delay_us(unsigned us);
static inline void touch_sleep_ms(unsigned ms);

/* Input levels seen on the bus, one bit per pin in touch_spi_pin's order. */
struct touch_spi_levels {
    unsigned high, low, mismatched;
};

/* Compute minimum cntvct_el0 ticks for one SPI Mode 0 half-cycle (+1 tick guarantees >= the half cycle
 * across counter tick boundaries). */
static inline uint64_t touch_spi_half_cycle_ticks(uint64_t cntfrq_hz, unsigned max_hz)
{
    if (!cntfrq_hz || !max_hz) return 2;
    const uint64_t half_cycle_ns = (500000000ULL + max_hz - 1) / max_hz;
    if (cntfrq_hz > (UINT64_MAX - 999999999ULL) / half_cycle_ns) return 2;
    return (cntfrq_hz * half_cycle_ns + 999999999ULL) / 1000000000ULL + 1;
}

/* Pure-TX byte: skips MISO reads and redundant MOSI writes when consecutive bits match. queued: only the controller samples
 * these edges, so they need not have reached the pins before the next one is paced.
 * Precondition: CS=0, CLK=0, MOSI matches *mosi_high. Leaves CLK=0 without trailing low pace. */
static inline void touch_spi_write_byte(struct touch_spi *spi, uint8_t tx, int *mosi_high, int queued)
{
    for (unsigned i = 0; i < 8; ++i) {
        const int bit = (tx & 0x80u) != 0;
        if (bit != *mosi_high) {
            touch_spi_set(spi, TOUCH_SPI_MOSI, bit);
            *mosi_high = bit;
        }
        if (queued) touch_spi_pace_queued(spi);
        else touch_spi_pace(spi);
        touch_spi_set(spi, TOUCH_SPI_CLK, 1);
        if (queued) touch_spi_pace_queued(spi);
        else touch_spi_pace(spi);
        touch_spi_set(spi, TOUCH_SPI_CLK, 0);
        tx = (uint8_t)(tx << 1);
    }
}

/* Pure-RX byte: MOSI stays low across the entire payload read.
 * Precondition: CS=0, CLK=0 held low >= half-cycle (first MISO bit settled), MOSI=0.
 * On Device-nGnRnE TLMM mappings the load orders behind the rising clock, and touch_spi_pace_loaded() anchors the high phase
 * on the returned value, so no barrier is needed before MISO is sampled.
 * Leaves CLK=0 held low >= half-cycle so consecutive calls stream seamlessly. */
static inline uint8_t touch_spi_read_byte(struct touch_spi *spi)
{
    uint8_t rx = 0;
    for (unsigned i = 0; i < 8; ++i) {
        touch_spi_set(spi, TOUCH_SPI_CLK, 1);
        const uint32_t sample = touch_spi_get(spi, TOUCH_SPI_MISO);
        touch_spi_pace_loaded(spi, sample);
        rx = (uint8_t)((rx << 1) | (sample & 1u));
        touch_spi_set(spi, TOUCH_SPI_CLK, 0);
        touch_spi_pace(spi);
    }
    return rx;
}

static inline void touch_spi_sample(struct touch_spi *spi, struct touch_spi_levels *levels, unsigned expected_outputs)
{
    unsigned now = 0;
    for (unsigned n = TOUCH_SPI_MISO; n <= TOUCH_SPI_CS; ++n) now |= (touch_spi_get(spi, (enum touch_spi_pin)n) & 1u) << n;
    levels->high |= now;
    levels->low |= ~now & 0xfu;
    levels->mismatched |= (now ^ expected_outputs) & 0xeu;
}

/* Both directions at once, every edge on the pins before it is paced; levels, unless null, collects what the bus shows. */
static inline uint8_t touch_spi_exchange_byte(struct touch_spi *spi, uint8_t tx, struct touch_spi_levels *levels)
{
    uint8_t rx = 0;
    for (unsigned i = 0; i < 8; ++i) {
        const int bit = (tx & 0x80u) != 0;
        const unsigned mosi = bit ? 1u << TOUCH_SPI_MOSI : 0u;
        touch_spi_set(spi, TOUCH_SPI_MOSI, bit);
        touch_spi_pace(spi);
        if (levels) touch_spi_sample(spi, levels, mosi);
        touch_spi_set(spi, TOUCH_SPI_CLK, 1);
        touch_spi_pace(spi);
        if (levels) touch_spi_sample(spi, levels, mosi | 1u << TOUCH_SPI_CLK);
        rx = (uint8_t)((rx << 1) | (touch_spi_get(spi, TOUCH_SPI_MISO) & 1u));
        touch_spi_set(spi, TOUCH_SPI_CLK, 0);
        tx = (uint8_t)(tx << 1);
    }
    return rx;
}

static inline void touch_spi_begin(struct touch_spi *spi)
{
    touch_spi_set(spi, TOUCH_SPI_CS, 0);
    touch_spi_barrier(spi);
    touch_delay_us(2);
}

static inline void touch_spi_end(struct touch_spi *spi)
{
    touch_spi_pace(spi);
    touch_spi_set(spi, TOUCH_SPI_CS, 1);
    touch_spi_barrier(spi);
    touch_delay_us(2);
}

#endif
