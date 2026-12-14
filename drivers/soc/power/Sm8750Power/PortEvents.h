/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* The USB-C port events' fan-out (Sm8750AdspContract.h, "USB-C port events"): Sm8750Power's side. A small read-only table of client
 * callbacks and the one call the charger driver makes after its codec took a port notification: nothing here sends, acknowledges
 * or decides anything; without a registered client a notification costs one atomic load.
 * Portable C, no allocation, no I/O; registration and delivery use atomics (no lock: a client registers from its own thread while
 * Sm8750Power's thread may be delivering). Host-tested (tests/port_events_host.cpp). docs/drivers/displayport.md D2. */
#ifndef SM8750_PORT_EVENTS_H
#define SM8750_PORT_EVENTS_H
#include <stdint.h>
#include "Sm8750AdspContract.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Sm8750Power's thread only: the notification as received (data, length) to every registered client, in slot order. Returns the
 * number of clients called. */
unsigned sm8750_port_publish(const uint8_t *data, uint32_t length);
/* Host tests only (built with SM8750_PORT_EVENTS_TEST): every slot free again, the count back to 0. */
void sm8750_port_reset_for_test(void);

#ifdef __cplusplus
}
#endif
#endif
