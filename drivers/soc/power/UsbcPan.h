// SPDX-License-Identifier: BSD-2-Clause-Patent
// The two requests of the DSP's USB-C notifications (PMIC GLINK owner 0x800c, Linux drivers/soc/qcom/pmic_glink_altmode.c): send them,
// and go on after one. The firmware's port state machine stands until each notification is acknowledged. One request at a time; one
// that stays unanswered for a second is sent again.
#pragma once
#include <stdint.h>

static constexpr uint32_t USBC_PAN_OWNER = 0x800cu;
struct UsbcPan {
    static constexpr unsigned kRequestBytes = 24;
    static constexpr uint32_t kAnswerMs = 1000;
    bool enable = false, ack = false;   // to be sent
    uint8_t port = 0;                   // the one to acknowledge
    enum : uint8_t { Nothing, Enable, Ack } inFlight = Nothing;
    uint64_t sentMs = 0;

    // Whether it is a notification, which has to be acknowledged.
    bool receive(const uint8_t *b, unsigned size)
    {
        const auto word = [b](unsigned at) { return uint32_t(b[at]) | uint32_t(b[at + 1]) << 8 | uint32_t(b[at + 2]) << 16 | uint32_t(b[at + 3]) << 24; };
        if (size < 12 || word(0) != USBC_PAN_OWNER) return false;
        if (word(4) == 1 && word(8) == 0x15) inFlight = Nothing;
        return word(4) == 2 && (word(8) & 0xff) == 0x16 && size >= 16;
    }
    void acknowledge(uint8_t of) { ack = true; port = of; }
    // The request to send now, if any.
    bool next(uint64_t nowMs, uint8_t *b)
    {
        if (inFlight != Nothing) {
            if (nowMs - sentMs < kAnswerMs) return false;
            unsent();
        }
        if (!ack && !enable) return false;
        inFlight = ack ? Ack : Enable;
        (ack ? ack : enable) = false;
        sentMs = nowMs;
        const uint32_t words[] = {USBC_PAN_OWNER, 1, 0x15, inFlight == Ack ? 0x11u : 0x10u, inFlight == Ack ? port : 0u, 0};
        for (unsigned i = 0; i < kRequestBytes; ++i) b[i] = uint8_t(words[i / 4] >> 8 * (i % 4));
        return true;
    }
    // The last request did not go out, or nobody answered it.
    void unsent()
    {
        ack |= inFlight == Ack;
        enable |= inFlight == Enable;
        inFlight = Nothing;
    }
};
