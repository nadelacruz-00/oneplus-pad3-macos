// SPDX-License-Identifier: GPL-2.0-only
#include "../BleReports.h"
#include <cassert>
#include <cstdio>
#include <cstring>

namespace {
using namespace erhaible;

// Walk the virtual keyboard's HID short items independently of the callback's length table.
void framing(const uint8_t *map, unsigned length) {
    unsigned input[256]{}, output[256]{}, id = 0, size = 0, count = 0, usages = 0;
    for (unsigned i = 0; i < length;) {
        const unsigned tag = map[i++];
        const unsigned n = (tag & 3) == 3 ? 4 : tag & 3;
        assert(tag != 0xfe && i + n <= length);
        switch (tag) {
            case 0x85: id = map[i]; break;
            case 0x75: size = map[i]; break;
            case 0x95: count = map[i]; break;
            case 0x81: input[id] += size * count; break;
            case 0x91: output[id] += size * count; break;
            case 0x09:
            case 0x0a:
                // applyKeys() reads report 2's bits in this usage order.
                if (id == 2) {
                    assert(usages < sizeof(consumerBits) / sizeof(consumerBits[0]));
                    assert(consumerBits[usages++] == (n == 1 ? map[i] : map[i] | unsigned(map[i + 1]) << 8));
                }
                break;
        }
        i += n;
    }
    assert(input[1] == 64 && input[2] == 16 && !input[3]);
    assert(usages == sizeof(consumerBits) / sizeof(consumerBits[0]));
    for (unsigned i = 0; i < 256; ++i) {
        assert(output[i] == (i == 1 ? 8u : 0u)); // Keyboard LEDs only.
        if (i < 1 || i > 2) assert(!input[i]);
        if (i == 3) continue;
        assert(reportSize(i) == (input[i] ? 1 + input[i] / 8 : 0));
    }
}

// Keep the last byte significant in all three report types.
Report frame(unsigned index) {
    if (index % 3 == 0) return {{1, 2, 0, 4, 5, 6, 7, 8, uint8_t(9 + index)}};
    if (index % 3 == 1) return {{2, uint8_t(index), 1}};
    Report pad{{3}};
    pad.bytes[26] = uint8_t(index);
    pad.bytes[29] = 2;
    return pad;
}

void expect(Inbox &q, unsigned index) {
    Report actual;
    assert(!q.release && q.pop(actual));
    const Report wanted = frame(index);
    assert(!std::memcmp(actual.bytes, wanted.bytes, sizeof(wanted.bytes)));
}

void empty(Inbox &q) {
    Report r;
    assert(!q.count && !q.pop(r));
    for (const auto &slot : q.pending)
        for (auto byte : slot.bytes) assert(!byte); // No stale keystrokes.
}

void ordering() {
    Inbox q[2]{};
    for (auto &in:q) { in.select(true); in.release=false; }
    Report down=frame(0), click=frame(2), up=frame(3), r{};
    down.sequence=1; click.sequence=2; up.sequence=3;
    q[0].push(down); q[1].push(click); q[0].push(up);
    for (unsigned i=1; i<=3; ++i)
        assert(nextReport(q,true,true,r) && r.sequence==i);
    assert(!nextReport(q,true,true,r));
    q[1].push(click); q[0].push(up);
    assert(nextReport(q,true,false,r) && r.sequence==3);
    assert(!nextReport(q,true,false,r));
    assert(nextReport(q,true,true,r) && r.sequence==2);
    assert(!nextReport(q,true,true,r));
    empty(q[0]); empty(q[1]);
}

void queue() {
    Inbox q{};
    q.push(frame(0));
    empty(q);
    q.select(true);
    assert(q.release);
    q.release = false;

    // Drain part of a full queue, then refill past the end of the ring.
    constexpr unsigned capacity = Inbox::capacity;
    constexpr unsigned partial = capacity / 2;
    for (unsigned i = 0; i < capacity; ++i) q.push(frame(i));
    q.select(true);
    for (unsigned i = 0; i < partial; ++i) expect(q, i);
    for (unsigned i = capacity; i < capacity + partial; ++i) q.push(frame(i));
    for (unsigned i = partial; i < capacity + partial; ++i) expect(q, i);
    empty(q);

    // Overflow with a nonzero head. The worker must see release before new input.
    for (unsigned i = 0; i < capacity; ++i) q.push(frame(i));
    assert(!q.release && q.count == capacity);
    q.push(frame(capacity));
    q.push(frame(capacity + 1));
    assert(q.release && q.count == 2);
    q.release = false;
    expect(q, capacity);
    expect(q, capacity + 1);
    empty(q);

    // A malformed input requests release even if the prior press was already read.
    q.push(frame(0));
    expect(q, 0);
    q.clear();
    assert(q.release && q.enabled);
    empty(q);
    q.release = false;

    q.push(frame(0));
    q.push(frame(1));
    q.select(false); // Wired takes priority even if BLE callbacks continue.
    assert(q.release);
    q.release = false;
    q.select(false);
    q.push(frame(2));
    assert(!q.release);
    empty(q);
    q.select(true);
    q.push(frame(3));
    assert(q.release);
    q.release = false;
    expect(q, 3);
    empty(q);
}
}

// A detached cover counts as a keyboard from its first key on: not for the touchpad, nor for the empty report of a new link.
static void typing() {
    const uint8_t a[9] = {1, 0, 0, 4}, shift[9] = {1, 2}, released[9] = {1}, volume[3] = {2, 0x40}, silent[3] = {2};
    uint8_t touch[Decoder::reportSize] = {3, 0xff, 0xff};
    assert(typed(a) && typed(shift) && typed(volume));
    assert(!typed(released) && !typed(silent) && !typed(touch));
}

int main() {
    framing(keys, sizeof(keys));
    assert(reportSize(3) == 30);
    queue();
    ordering();
    typing();
    std::puts("BLE reports passed (keyboard framing, FIFO, overflow, ordering, wired priority)");
}
