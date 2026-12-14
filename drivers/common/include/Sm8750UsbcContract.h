/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* The DSP's UCSI owner 0x800b on the charger's GLINK channel PMIC_RTR_ADSP_APPS, and the connector snapshot the charger driver
 * publishes from it.
 *
 * The framing (Linux drivers/usb/typec/ucsi/ucsi_glink.c read as the specification): every message starts with {owner, type 1, opcode}
 * (three little-endian words). UCSI: a read request is that header alone (opcode 0x11), answered with the header, the PPM's buffer
 * (48 bytes for UCSI 1.x: VERSION 0, CCI 4, CONTROL 8, MESSAGE_IN 16, MESSAGE_OUT 32; 528 for 2.x) and a return code; a write request
 * (opcode 0x12) is the header, a whole buffer (the command in CONTROL) and a reserved word, answered with the header and a return code;
 * a notification (opcode 0x13: read the CCI now) is the header and three words. */
#ifndef SM8750_USBC_CONTRACT_H
#define SM8750_USBC_CONTRACT_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define SM8750_USBC_OWNER_UCSI 0x800bu
#define SM8750_USBC_UCSI_READ 0x11u
#define SM8750_USBC_UCSI_WRITE 0x12u
#define SM8750_USBC_UCSI_NOTIFY 0x13u
#define SM8750_USBC_BUFFER_V1 48u
#define SM8750_USBC_BUFFER_V2 528u
#define SM8750_USBC_MAX_MESSAGE (12u + SM8750_USBC_BUFFER_V2 + 4u)   /* a UCSI 2.x write request: 544 bytes */

/* The reader checks the expiry itself, so a publisher that stopped reads as stale. */
#define SM8750_USBC_OBSERVATION_VERSION 1u
typedef struct {
    uint32_t version, owned, ready, valid, generation, seq;
    uint64_t updated_ms, expires_ms;
    uint16_t ucsi_version;
    uint8_t connector, status_bytes, status[16];
} Sm8750UsbcObservation;
static inline int sm8750_usbc_observation_fresh(const Sm8750UsbcObservation *s, uint64_t now_ms)
{
    return s->version == SM8750_USBC_OBSERVATION_VERSION && s->owned && s->ready && s->valid &&
           s->connector == 1 && s->status_bytes >= 9 && s->status_bytes <= 16 &&
           now_ms >= s->updated_ms && now_ms <= s->expires_ms;
}
void sm8750_usbc_observation(Sm8750UsbcObservation *out);

#ifdef __cplusplus
}
#endif
#endif
