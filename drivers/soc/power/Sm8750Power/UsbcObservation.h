/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Copyright (c) 2026 Leo Zhang. */
#pragma once
#include "ChargeContract.h"
#include "Sm8750UsbcContract.h"

/* Called only by the command owner's worker. An ACK's
 * MessageIn is never exposed as connector status. No commands are generated. */
static inline Sm8750UsbcObservation sm8750_usbc_observe(const Sm8750ChargeContract *c,
                                                     int owned, int ready, uint64_t now_ms)
{
    Sm8750UsbcObservation s = {};
    s.version = SM8750_USBC_OBSERVATION_VERSION;
    s.owned = owned != 0;
    s.ready = owned && ready && c->linked && c->initialized && !c->quarantined;
    s.valid = s.ready && sm8750_contract_status_fresh(c, now_ms);
    s.generation = c->generation; s.seq = c->seq;
    s.updated_ms = c->updated_ms; s.expires_ms = c->updated_ms + SM8750_CONTRACT_FRESH_MS;
    s.ucsi_version = c->version; s.connector = c->connector;
    if (s.valid) {
        s.status_bytes = c->status_bytes;
        for (unsigned i = 0; i != 16; ++i) s.status[i] = c->status_raw[i];
    }
    return s;
}
