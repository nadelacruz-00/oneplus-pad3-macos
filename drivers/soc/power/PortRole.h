// SPDX-License-Identifier: BSD-2-Clause-Patent
// Which way the port's power goes, one log line per change. UCSI reports a change without its cause: the partner asked over
// USB PD, the firmware did it, or one of our writes led to it. So the line gives the firmware's last VBUS command and the last
// write of charge() with their age. The writes that answer such a command follow the change's cause; OtgSource logs them.
#pragma once
#include "OtgSource.h"

namespace erhaipower {
struct PortRole {
    enum Way : uint8_t { Unknown, Nothing, Sink, Source };
    Way way = Unknown;
    bool pd = false;
    PbmSet write{};
    uint64_t wroteAt = 0;             // 0: none yet

    // Each write that went out.
    void sent(const PbmSet &w, uint64_t now) {
        if (w.tag != OtgSource::kTag) { write = w; wroteAt = now; }
    }
    // Each fresh connector status. status: bits 31:0 of UCSI's, the change bits 15:0 and the partner type 31:29 (Ucsi.h).
    // True: a line for the log.
    bool read(bool connected, bool sink, bool isPd, uint32_t status, const OtgSource &otg, uint64_t now, char *line, size_t size) {
        const Way was = way;
        const bool wasPd = pd;
        way = !connected ? Nothing : sink ? Sink : Source;
        pd = connected && isPd;
        if (way == was && pd == wasPd) return false;
        static const char *const names[] = {"not read yet", "nothing attached", "we sink", "we source"};
        int n = snprintf(line, size, "%s%s, before %s%s; partner type %u, UCSI change 0x%x", names[way], pd ? ", PD" : "",
                         names[was], wasPd ? ", PD" : "", unsigned(status >> 29), unsigned(status & 0xffff));
        if (otg.command) n += snprintf(line + n, size - n, "; the firmware's 0x%x %llu ms ago", unsigned(otg.command),
                                       (unsigned long long)(now - otg.commandAt));
        if (wroteAt) snprintf(line + n, size - n, "; our charge write 0x%x, %u = %u %llu ms ago", unsigned(write.opcode),
                              unsigned(write.property), unsigned(write.value), (unsigned long long)(now - wroteAt));
        return true;
    }
};
}
