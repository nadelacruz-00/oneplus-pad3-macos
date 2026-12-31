// SPDX-License-Identifier: BSD-2-Clause-Patent
// The console's reader of the kernel log ring (Sm8750Dwc3's port 0, docs/drivers/usb-device-debug.md section 18). The ring's header
// says only where the writer is now: start = total % cap and size = min(total, cap), stored under a lock after the bytes
// (osfmk/console/serial_console.c), or the message buffer's write index. The reader keeps absolute positions over it.
// - A reader overtaken by the writer skips to the oldest retained byte (with a margin from the writer) and counts what was lost.
// - The port's first open of the boot replays the retained log. A later open resumes where the last session
//   stopped: the bytes still queued or in flight at its close are sent again, so a few lines may repeat but none is skipped.
// - While the port is open and its host awake the USB thread syncs at least once a second (its backstop). Otherwise it sleeps, and
//   the writer may go round any number of times: after kGapUs without a sync a ring the header calls full holds cap bytes.
//   Positions stay right (they are taken mod cap); the laps nobody saw are missing from `lost`.
// Portable: Sm8750Dwc3.cpp holds one, tests/log_cursor_host.cpp drives it against a model of the writer.
#pragma once
#include <stdint.h>

namespace sm8750usb {

struct LogCursor {
  static constexpr uint64_t kGapUs = 2000000;       // twice the USB thread's backstop: nobody followed the writer

  uint32_t cap = 0;            // the ring's bytes (0: no ring)
  uint32_t base = 0;           // the ring index of absolute position 0
  uint32_t lastStart = 0;      // the header's write index as last taken
  uint64_t written = 0;        // the writer, absolute (0 = the oldest byte retained at init)
  uint64_t syncedAtUs = 0;
  uint64_t sent = 0;           // the reader, absolute
  uint64_t resumeAt = 0;       // where the next session starts (set at a close)
  bool opened = false;         // a session was opened this boot
  uint64_t lost = 0;           // bytes overwritten before they were sent
  uint32_t laps = 0, sessions = 0;

  uint32_t margin() const { return cap / 8 < 16384 ? cap / 8 : 16384; }   // kept from the writer when skipping to the oldest byte
  uint32_t index(uint64_t at) const { return uint32_t((base + at) % cap); }
  // The oldest byte that can be read safely now: a full ring behind the writer, less the margin.
  uint64_t oldest() const { return written + margin() > cap ? written + margin() - cap : 0; }

  // The header as the ring is mapped: start (the write index) and size (the bytes retained).
  void init(uint32_t capacity, uint32_t start, uint32_t size, uint64_t nowUs)
  {
    *this = LogCursor();
    cap = capacity;
    if (!cap) return;
    if (size > cap) size = cap;
    start %= cap;
    base = (start + cap - size) % cap;
    lastStart = start;
    written = size;
    syncedAtUs = nowUs;
  }

  // The header now.
  void sync(uint32_t start, uint32_t size, uint64_t nowUs)
  {
    if (!cap) return;
    start %= cap;
    const bool gap = nowUs - syncedAtUs > kGapUs;
    syncedAtUs = nowUs;
    written += (start + cap - lastStart) % cap;
    lastStart = start;
    if (gap && size >= cap && written < cap) written += cap;
  }

  // Bytes that may be sent now, from index(sent). A reader the writer has overtaken first skips to oldest() (counted in lost).
  uint32_t readable()
  {
    if (!cap) return 0;
    const uint64_t floor = oldest();
    if (sent < floor) {
      lost += floor - sent;
      ++laps;
      sent = floor;
    }
    return uint32_t(written - sent);
  }
  void consume(uint32_t n) { sent += n; }

  // The console port opened. The boot's first session replays the retained log; a later one resumes (true).
  bool open()
  {
    const bool resumed = opened;
    sent = resumed ? resumeAt : oldest();   // what the ring no longer holds is not this session's loss
    opened = true;
    ++sessions;
    return resumed;
  }
  // The console port closed (the host closed it, or a bus reset). unsent: the bytes that had not reached the host (still queued for
  // the port, or in a bulk IN transfer that did not complete); the next session sends them again.
  void close(uint64_t unsent) { resumeAt = sent > unsent ? sent - unsent : 0; }
  // The monitor: `log` replays everything retained, `live on` goes on from now.
  void rewind(bool replay) { sent = replay ? oldest() : written; }
  // Bytes not sent yet (the banner's number).
  uint64_t behind() const { return written > sent ? written - sent : 0; }
};

}  // namespace sm8750usb
