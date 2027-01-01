// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "../TrackpadFeatures.h"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>

using erhaiwire::Contacts;
using namespace erhaimt;
constexpr auto &cover = erhaimt::surface;
constexpr int midX = cover.maxX / 2, midY = cover.maxY / 2;

// Read the little-endian bit stream independently of the byte-oriented encoder.
static unsigned bits(const uint8_t *p, unsigned first, unsigned width) {
    unsigned value = 0;
    for (unsigned i = 0; i < width; ++i) {
        unsigned bit = first + i;
        value |= ((p[bit / 8] >> (bit % 8)) & 1u) << i;
    }
    return value;
}
static int signed13(unsigned v) { return (int(v) ^ 4096) - 4096; }
struct Finger { int x, y; unsigned state, id, identity; };
static std::vector<Finger> decode(const InputReport &r, unsigned count, unsigned ms, bool click) {
    assert(r.length == 12 + 9 * count && r.bytes[0] == 2 && r.bytes[1] == click);
    for (unsigned i = 2; i < 7; ++i) assert(!r.bytes[i]);
    assert(r.bytes[8] == 0x31 && bits(r.bytes + 9, 0, 3) == unsigned(click));
    assert(bits(r.bytes + 9, 3, 21) == (ms & 0x1fffff));
    std::vector<Finger> fingers;
    bool active = click;
    for (unsigned n = 12; n < r.length; n += 9) {
        const uint8_t *p = r.bytes + n;
        Finger f = {signed13(bits(p, 0, 13)), signed13(bits(p, 13, 13)),
                    bits(p, 29, 3), bits(p, 64, 4), bits(p, 26, 3)};
        assert(f.id >= 1 && f.id <= 5);
        assert((f.identity == fingerIdentity[f.id - 1] || f.identity == palmIdentity) && bits(p, 68, 4) == 8);
        assert(f.state == 3 || f.state == 4 || f.state == 7);
        bool down = f.state != 7;
        active |= down;
        assert(p[4] == (down ? 20 : 0) && p[5] == p[4]);
        assert(p[6] == (down ? 10 : 0) && p[7] == (down ? 5 : 0));
        fingers.push_back(f);
    }
    assert(r.bytes[7] == (active ? 3 : 2));
    return fingers;
}

static void input() {
    Contacts raw{}, last{};
    unsigned ms = 0x1ffffe;
    std::vector<InputReport> frames;
    auto feed = [&](std::vector<uint8_t> p) {
        frames.clear();
        return raw.update(p.data(), p.size(), [&](const Contacts &now) {
            InputReport r{};
            r.encode(last, now, cover, ms);
            frames.push_back(r);
            last = now;
        });
    };
    assert(feed({0,2}));
    decode(frames.at(0), 0, ms, true);
    for (unsigned i = 0; i < 5; ++i) {
        ++ms;
        assert(feed({uint8_t(16*i+3),uint8_t(i),0,uint8_t(i*2),0,0xab,0xcd,1,0}));
        assert(frames.size() == 1 && raw.slots[i].flags == 3);
        auto fingers = decode(frames[0], i+1, ms, false);
        for (unsigned j = 0; j <= i; ++j) {
            assert(fingers[j].id == j+1 && fingers[j].state == (i == j ? 3u : 4u));
            assert(fingers[j].identity == fingerIdentity[j]);
            assert(fingers[j].x == int(j)-midX && fingers[j].y == midY-int(2*j));
        }
    }
    // Release, reuse and move slot 1 in one packet (other slots stay down).
    assert(feed({0x10,0xff,0xff,0xff,0xff, 0x12,10,0,9,0, 0x12,15,0,12,0,3,2}));
    assert(frames.size() == 2);
    auto old = decode(frames[0], 5, ms, true)[1];
    auto fresh = decode(frames[1], 5, ms, true)[1];
    assert(old.state == 7 && old.id == 2 && old.identity == fingerIdentity[1] && old.x == 1-midX && old.y == midY-2);
    assert(fresh.state == 3 && fresh.id == 2 && fresh.identity == palmIdentity && fresh.x == 15-midX && fresh.y == midY-12);
    // A final move preceding an up in the same packet supplies its stop position.
    assert(feed({0x12,60,0,70,0, 0x10,0,0,0,0,2,0}));
    auto finalPoint = decode(frames.at(0),5,ms,false)[1];
    assert(finalPoint.state == 7 && finalPoint.identity == palmIdentity && finalPoint.x == 60-midX && finalPoint.y == midY-70);
    assert(feed({0x12,15,0,12,0,1,0}));
    const int xs[] = {0, cover.maxX, 65535};
    const int ys[] = {0, cover.maxY, 65535};
    for (int x : xs) for (int y : ys) {
        assert(feed({2,uint8_t(x),uint8_t(x >> 8),uint8_t(y),uint8_t(y >> 8),1,0}));
        auto f = decode(frames[0],5,ms,false)[0];
        assert(f.x == std::min(x, cover.maxX) - midX && f.y == midY - std::min(y, cover.maxY));
    }
    assert(!feed({}) && !feed({1}) && !feed({2,0,0,0,1,0}));
    assert(!feed(std::vector<uint8_t>(32,6)) && frames.empty());
    InputReport released{};
    released.encode(last, last.released(), cover, ++ms);
    auto stopped = decode(released,5,ms,false);
    for (const auto &f : stopped) assert(f.state == 7);
    assert(stopped.front().x == cover.maxX-midX && stopped.front().y == midY-cover.maxY);
}

static void features() {
    Features state = {0,true};
    FeatureReport r{}, db{};
    auto get = [&](unsigned id, unsigned cap) { return state.get(id,cover,cap,r); };
    auto set = [&](unsigned id, std::initializer_list<uint8_t> bytes) {
        return state.set(id,bytes.begin(),bytes.size(),cover);
    };
    using R = GetResult;
    assert(get(1,5) == R::unknown);
    assert(get(0,2) == R::success && r.bytes[0] == 0 && r.bytes[1] == 1);
    assert(get(0,1) == R::shortBuffer);
    assert(get(0xdb,74) == R::success && r.length == 74 && r.bytes[1] == 1);
    db = r;
    unsigned offset = 2;
    const unsigned ids[] = {0xd1,0xd3,0xd0,0xa1,0xd9,0x7f,0xc8,2,0xdb};
    const unsigned sizes[] = {2,13,16,7,17,5,2,2,74};
    for (unsigned i = 0; i < 9; ++i) {
        uint8_t id = ids[i];
        assert(set(0xb001,{1,id}));
        assert(get(1,4) == R::shortBuffer && get(0xa001,5) == R::success);
        assert(r.length == 5 && r.bytes[0] == 1 && r.bytes[1] == id && !r.bytes[2]);
        assert(bits(r.bytes+3,0,16)+1 == sizes[i]);
        assert(get(id,sizes[i]-1) == R::shortBuffer);
        assert(get(id,100) == R::success && r.length == sizes[i] && r.bytes[0] == id);
        if (i < 6) {
            assert(bits(db.bytes + offset,0,16) == r.length);
            offset += 2;
            assert(offset + r.length <= db.length && !memcmp(db.bytes+offset,r.bytes,r.length));
            offset += r.length;
        }
        if (id == 0xd1) assert(r.bytes[1] == 0x81);
        if (id == 0xd9) {
            assert(bits(r.bytes + 1,0,32)==cover.width && bits(r.bytes + 5,0,32)==cover.height);
            const int bounds[] = {-2*midX,5000+2*(midY-cover.maxY),2*(cover.maxX-midX),5000+2*midY};
            for (int j=0;j<4;++j) assert(int16_t(bits(r.bytes+9+2*j,0,16))==bounds[j]);
        }
    }
    assert(offset == db.length);
    for (unsigned id=0;id<256;++id) {
        if (id<2 || std::find(std::begin(ids),std::end(ids),id)!=std::end(ids)) continue;
        assert(get(id,100) == R::unknown && !set(1,{1,uint8_t(id)}));
    }
    assert(!set(1,{}) && !set(1,{0xd9}) && !set(1,{2,0xd9}));
    assert(!set(1,{1,0xd9,0}) && !set(1,{1,1}) && !set(0xd9,{0xd9,0}));
    assert(get(1,5)==R::success && r.bytes[1]==0xdb);
    assert(!set(2,{2,2}) && !set(2,{1,0}) && !set(2,{0}));
    assert(set(2,{2,0}) && get(2,2)==R::success && !r.bytes[1]);
    assert(!set(0,{0}) && !set(0,{1}) && !set(0,{0,2}));
    assert(get(0,2)==R::success && !r.bytes[1]);
    assert(set(0,{0,1}) && get(2,2)==R::success && r.bytes[1]);
    assert(set(0,{0,0}) && get(0,2)==R::success && !r.bytes[1]);

    // A D9 dimension larger than 64 Ki units must survive all four bytes.
    Surface wide = cover;
    wide.width = 0x123456;
    wide.height = 0xabcdef;
    assert(state.get(0xd9, wide, 17, r) == R::success);
    assert(bits(r.bytes + 1,0,32)==wide.width && bits(r.bytes + 5,0,32)==wide.height);
}

// Exercise the report 31 decoder and the negotiated D9 rectangle together.
// HSTFrameParser doubles signed report coordinates and biases Y by 5000.
static void surfaceCorners() {
    Features features{};
    FeatureReport descriptor{};
    assert(features.get(0xd9, cover, 17, descriptor) == GetResult::success);
    auto bound = [&](unsigned index) {
        return int16_t(bits(descriptor.bytes + 9 + 2 * index, 0, 16));
    };
    for (int x : {0, cover.maxX}) for (int y : {0, cover.maxY}) {
        Contacts previous{}, current{};
        current.slots[0] = {uint16_t(x), uint16_t(y), 2};
        InputReport report{};
        report.encode(previous, current, cover, 0);
        auto finger = decode(report, 1, 0, false).at(0);
        assert(2 * finger.x == bound(x ? 2 : 0));
        assert(2 * finger.y + 5000 == bound(y ? 1 : 3));
    }
}

static void descriptor() {
    unsigned depth=0, page=0, usage=0, size=0, count=0, id=0;
    unsigned app=0, inputBits[256]={}, featureBits[256]={};
    const unsigned usages[] = {0x10002,0xd0005,0xff00000c};
    const auto &d = kTrackpadDescriptor;
    for (unsigned i=0; i<sizeof(d);) {
        unsigned tag=d[i++], n=tag&3, value=0;
        if (n==3) n=4;
        assert(i+n <= sizeof(d));
        for(unsigned j=0;j<n;++j) value |= unsigned(d[i++]) << (8*j);
        switch (tag & ~3u) {
        case 0x04: page=value; break;
        case 0x08: usage=value; break;
        case 0xa0:
            if (!depth) {assert(app<3 && value==1 && usages[app++]==(page<<16 | usage));}
            ++depth; break;
        case 0xc0: assert(depth); --depth; break;
        case 0x74: size=value; break;
        case 0x94: count=value; break;
        case 0x84: id=value; break;
        case 0x80: inputBits[id]+=size*count; break;
        case 0xb0: featureBits[id]+=size*count; break;
        }
    }
    Features state{0,true};
    FeatureReport report{};
    const uint8_t select[] = {1,0xdb};
    assert(state.set(1,select,sizeof(select),cover));
    for (unsigned page=1; page<256; ++page) {
        if (!featureBits[page]) {
            assert(state.get(page,cover,sizeof(report.bytes),report) == GetResult::unknown);
            continue;
        }
        assert(state.get(page,cover,sizeof(report.bytes),report) == GetResult::success);
        assert((report.length-1)*8 == featureBits[page] && report.bytes[0] == page);
    }
    assert(!depth && app==3 && inputBits[2]==7*8 && inputBits[0x3f]==16*8);
    assert(1+inputBits[0x44]/8 >= 57 && 1+featureBits[0xdb]/8 == 74);
}
static void lifecycle() {
    Trackpad input{};
    auto &host = input.features;
    const uint8_t select[] = {1,0xdb}, disable[] = {2,0};
    unsigned calls = 0;
    bool success = false;
    auto send = [&](const Contacts &, const Contacts &) { ++calls; return success; };
    Contacts contact{};
    contact.slots[0] = {20,40,3};
    contact.buttons = 1;
    input.publish(contact,send);  // Initial down failed. No path needs a stop.
    assert(calls == 1 && input.resync && !input.delivered.occupied());
    success = true;
    input.publish(contact,send);
    assert(calls == 2 && !input.resync && input.delivered.occupied());

    assert(host.set(1,select,sizeof(select),cover) && host.set(2,disable,sizeof(disable),cover));
    input.raw = contact;
    success = false;
    input.release(send);  // Sleep or MCU restart with the HID child still attached.
    assert(calls == 3 && !input.raw.occupied() && input.delivered.occupied() && input.resync);
    input.publish(contact,send);  // Failed release blocks the following contact.
    assert(calls == 4 && input.resync);
    FeatureReport r{};
    assert(host.get(1,cover,5,r) == GetResult::success && r.bytes[1] == 0xdb);
    assert(host.get(2,cover,2,r) == GetResult::success && r.bytes[1] == 0);
    success = true;
    input.release(send);
    input.release(send);
    assert(calls == 5 && !input.resync && !input.delivered.occupied());
    assert(host.get(0,cover,2,r) == GetResult::success && r.bytes[1] == 0);

    const uint8_t enable[] = {2,1};
    assert(host.set(2,enable,sizeof(enable),cover));
    input.publish(contact,send);
    success = false;
    input.publish(contact.released(),send);
    std::vector<bool> recovery;
    input.publish(contact,[&](const Contacts &last, const Contacts &now) {
        assert(last.occupied() != now.occupied());
        recovery.push_back(now.occupied());
        return true;
    });
    assert((recovery == std::vector<bool>{false,true}));
    assert(input.delivered.occupied() && !input.resync);
}

static void clockAndHeartbeat() {
    // FrameClock guarantees strictly increasing timestamps across split frames in the same millisecond
    // and never moves backward, while catching up cleanly once real elapsed time advances.
    FrameClock clk{};
    clk.sampled(0, 0);
    assert(clk.next() == 0);
    assert(clk.next() == 1);       // same-ms split frame gets +1 ms
    assert(clk.next() == 2);
    clk.sampled(10, 0);
    assert(clk.next() == 10);      // real clock catches up without drift
    clk.sampled(9, 0);
    assert(clk.next() == 11);      // non-monotonic source never steps backward
    clk.reset();
    clk.sampled(5, 0);
    assert(clk.next() == 5);

    // Ten frames read together after a pause keep a scan interval between them; the lead is gone within half a second.
    clk.reset();
    clk.paced(1000);
    uint64_t time = clk.next();
    for (unsigned i = 0; i < 10; ++i) {
        clk.paced(1075);
        const uint64_t at = clk.next();
        assert(at == (i ? time + 7 : 1075));
        time = at;
    }
    // Release after a burst clears stale ahead once wall time catches up,
    // and stays strictly monotonic when wall time is still behind lastMs.
    {
        FrameClock rel = clk;
        rel.sampled(1325, 0);
        assert(rel.next() == 1325);
        rel = clk;
        rel.sampled(1075, 0);
        assert(rel.next() == time + 1);
    }
    for (unsigned i = 1; i <= 63; ++i) {
        clk.paced(1075 + 8 * i);
        const uint64_t at = clk.next();
        assert(at - time >= 7 && at - time <= 8);
        time = at;
    }
    assert(time == 1075 + 8 * 63);

    // Split packet from Contacts::update through FrameClock produces strictly increasing MT2 timestamps.
    Contacts raw{}, last{};
    raw.slots[0] = {100, 100, 2};
    last = raw;
    clk.reset();
    std::vector<unsigned> timestamps;
    const std::vector<uint8_t> split = {0x00,0,0,0,0, 0x02,120,0,130,0, 2,0};
    clk.paced(42);
    assert(raw.update(split.data(), split.size(), [&](const Contacts &now) {
        InputReport r{};
        const uint64_t ts = clk.next();
        r.encode(last, now, cover, ts);
        timestamps.push_back(bits(r.bytes + 9, 3, 21));
        last = now;
    }));
    assert(timestamps.size() == 2 && timestamps[0] == 42 && timestamps[1] == 43);

    // Wired cmd=3 hardware 100 us scan time (sampledScan):
    // 1. Batched frames keep exact 8 ms spacing across a 16-bit wrap.
    clk.reset();
    clk.sampledScan(500, false, 65500);
    assert(clk.next() == 500);
    clk.sampledScan(502, true, 44);   // +80 ticks = +8 ms across wrap
    assert(clk.next() == 508);
    clk.sampledScan(502, true, 124);  // +80 ticks = +8 ms
    assert(clk.next() == 516);
    // 2. Duplicate scan time (MCU repeated/synthesized report) stays strictly monotonic (+1 ms, not +7 ms).
    clk.sampledScan(502, true, 124);
    assert(clk.next() == 517);
    // 3. Backward scan time (MCU replayed cached older report) never jumps ~6.55 s or pulls lastScan back.
    clk.reset();
    clk.sampledScan(1000, false, 1000);
    assert(clk.next() == 1000);
    clk.sampledScan(1008, true, 990);   // backward delta wraps unsigned to 65526 (>= 10000)
    assert(clk.next() == 1008);
    clk.sampledScan(1010, true, 1080);  // delta from preserved lastScan=1000 is +80 (+8 ms)
    assert(clk.next() == 1016);
    // Guard also protects direct FrameClock::sampled() callers against wrapped backward deltas.
    clk.reset();
    clk.sampled(2000, 0);
    assert(clk.next() == 2000);
    clk.sampled(2008, 65526);
    assert(clk.next() == 2008);
    // 4. First contact (continuing == false) and clearScan() reset the scan baseline cleanly.
    clk.reset();
    clk.sampledScan(500, false, 200);
    assert(clk.next() == 500);
    clk.sampledScan(510, false, 20000); // new touch ignores old scan counter
    assert(clk.next() == 510);
    clk.clearScan();
    clk.sampledScan(518, true, 40000);  // cleared baseline starts fresh
    assert(clk.next() == 518);
    clk.sampledScan(518, true, 40080);
    assert(clk.next() == 526);
    // 5. Long pause (>= 1000 ms) within a touch snaps to wall time and refreshes lastScan.
    clk.sampledScan(1600, true, 50000);
    assert(clk.next() == 1600);
    clk.sampledScan(1601, true, 50080);
    assert(clk.next() == 1608);
    // 6. Split packet (two next() calls after a single sampledScan()) stays strictly increasing.
    clk.sampledScan(1601, true, 50160);
    assert(clk.next() == 1616 && clk.next() == 1617);
    // 7. Falling back to clearScan() + paced() on 5*N+2 payloads works without stale scan state.
    clk.clearScan();
    clk.paced(1601);
    assert(clk.next() == 1624);
    clk.sampledScan(1609, true, 100);   // baseline re-established cleanly after fallback
    assert(clk.next() == 1625);     // monotonic floor above lastMs=1624

    // Linux oneplus-pogo-keyboard.c heartbeat rule: never release routine pauses without rxErr;
    // after receive corruption, release stuck contacts once touchpad packets stop for >= 250 ms.
    {
        Trackpad pad{};
        pad.onRxError();  // idle error must not arm recovery for a later touch
        assert(!pad.rxErr && !pad.shouldReleaseOnHeartbeat(1000, 5000));
        pad.delivered.slots[0] = {500, 500, 3};
        pad.delivered.slots[1] = {700, 500, 3};
        pad.delivered.slots[2] = {900, 500, 3};
        assert(!pad.shouldReleaseOnHeartbeat(1000, 5000));  // clean UART: keep long drag alive
        pad.onRxError();
        assert(pad.rxErr);
        assert(!pad.shouldReleaseOnHeartbeat(1000, 1000));  // 0 ms since last touch
        assert(!pad.shouldReleaseOnHeartbeat(1000, 1249));  // 249 ms since last touch
        assert(pad.shouldReleaseOnHeartbeat(1000, 1250));   // 250 ms + rxErr: release
        assert(!pad.shouldReleaseOnHeartbeat(2000, 1500));  // clock behind lastTouchMs: no release
        pad.delivered = {};
        pad.delivered.buttons = 1;
        assert(pad.shouldReleaseOnHeartbeat(1000, 1250));   // stuck click after error: release
        pad.rxErr = false;
        assert(!pad.shouldReleaseOnHeartbeat(1000, 5000));  // clean click held: keep alive
    }
    // Multi-finger lost lift: a valid move/lift of another finger must not clear rxErr while id0 remains held.
    {
        Trackpad pad{};
        auto send = [](const Contacts &, const Contacts &) { return true; };
        pad.raw.slots[0] = {400, 400, 3};
        pad.raw.slots[1] = {600, 400, 3};
        pad.publish(pad.raw, send);
        pad.onRxError();                                    // id0 lift frame dropped
        pad.raw.slots[1].x = 620;
        pad.onTouchPacket();                                // id1 moves cleanly
        assert(pad.rxErr);
        pad.raw.slots[1].flags = 0;                         // id1 lifts; id0 still stuck
        pad.publish(pad.raw, send);
        pad.onTouchPacket();
        assert(pad.rxErr && pad.occupied());
        assert(pad.shouldReleaseOnHeartbeat(1000, 1250));
        pad.release(send);
        assert(!pad.occupied() && !pad.rxErr);
    }
    // Clean full lift clears rxErr so the next gesture starts cleanly.
    {
        Trackpad pad{};
        auto send = [](const Contacts &, const Contacts &) { return true; };
        pad.raw.slots[0] = {400, 400, 3};
        pad.publish(pad.raw, send);
        pad.onRxError();
        pad.raw.slots[0].flags = 0;
        pad.publish(pad.raw, send);
        pad.onTouchPacket();
        assert(!pad.occupied() && !pad.rxErr);
        pad.raw.slots[0] = {500, 500, 3};
        pad.publish(pad.raw, send);
        assert(!pad.shouldReleaseOnHeartbeat(1000, 5000));
    }
    // Failed final HID lift recovers on heartbeat even with clean UART, and failed release preserves state.
    {
        Trackpad pad{};
        bool allowSend = true;
        auto send = [&](const Contacts &, const Contacts &) { return allowSend; };
        pad.raw.slots[0] = {400, 400, 3};
        pad.publish(pad.raw, send);
        allowSend = false;
        pad.raw.slots[0].flags = 0;                         // raw now empty, HID lift fails
        pad.publish(pad.raw, send);
        assert(pad.resync && !pad.raw.occupied() && pad.delivered.occupied() && !pad.rxErr);
        assert(pad.shouldReleaseOnHeartbeat(1000, 1000));
        pad.release(send);                                  // still failing: keep resync and delivered
        assert(pad.resync && pad.delivered.occupied());
        allowSend = true;
        pad.release(send);
        assert(!pad.resync && !pad.delivered.occupied() && !pad.rxErr);
    }
    // Failed release after UART error keeps rxErr until a later release succeeds.
    {
        Trackpad pad{};
        bool allowSend = true;
        auto send = [&](const Contacts &, const Contacts &) { return allowSend; };
        pad.raw.slots[0] = {400, 400, 3};
        pad.publish(pad.raw, send);
        pad.onRxError();
        allowSend = false;
        pad.release(send);
        assert(pad.resync && pad.delivered.occupied() && pad.rxErr);
        allowSend = true;
        pad.release(send);
        assert(!pad.resync && !pad.occupied() && !pad.rxErr);
    }
}

static void palmRejection() {
    // 1. Resting palm on an empty pad emits no HID report, but the switch under it still clicks.
    {
        Trackpad pad{};
        unsigned sends = 0;
        auto send = [&](const Contacts &, const Contacts &) { ++sends; return true; };
        Contacts palmOnly{};
        palmOnly.slots[0] = {500, 500, 2};
        pad.publish(palmOnly, send);
        assert(sends == 0 && !pad.delivered.occupied());
        palmOnly.buttons = 1;
        pad.publish(palmOnly, send);
        assert(sends == 1 && pad.delivered.buttons == 1 && !pad.delivered.slots[0].down());
        pad.publish(palmOnly.released(), send);
        assert(sends == 2 && !pad.delivered.occupied());
    }
    // 2. Resting palm beside a dragging finger is stripped without affecting the finger.
    {
        Trackpad pad{};
        std::vector<InputReport> reports;
        auto send = [&](const Contacts &last, const Contacts &now) {
            InputReport r{};
            r.encode(last, now, cover, reports.size());
            reports.push_back(r);
            return true;
        };
        Contacts f{};
        f.slots[0] = {300, 400, 3};
        f.slots[1] = {900, 700, 2};  // resting palm (down=1, finger=0)
        pad.publish(f, send);
        assert(reports.size() == 1 && pad.delivered.slots[0].down() && !pad.delivered.slots[1].down());
        auto d0 = decode(reports.back(), 1, 0, false);
        assert(d0[0].id == 1 && d0[0].identity == fingerIdentity[0]);
        f.slots[0] = {350, 420, 3};
        pad.publish(f, send);
        assert(reports.size() == 2 && pad.delivered.slots[0].x == 350 && !pad.delivered.slots[1].down());
        pad.publish(f.released(), send);
        assert(reports.size() == 3 && !pad.delivered.occupied());
    }
    // 3. Multi-slot mid-stroke palm keeps the other finger moving and encodes only the palm slot as identity 6.
    {
        Trackpad pad{};
        std::vector<InputReport> reports;
        auto send = [&](const Contacts &last, const Contacts &now) {
            InputReport r{};
            r.encode(last, now, cover, reports.size());
            reports.push_back(r);
            return true;
        };
        Contacts two{};
        two.slots[0] = {300, 400, 3};
        two.slots[1] = {600, 400, 3};
        pad.publish(two, send);
        assert(reports.size() == 1 && pad.delivered.slots[0].down() && pad.delivered.slots[1].down());
        // Slot 1 turns palm: slot 0 stays active, slot 1 switches to MT2 palm identity (6).
        two.slots[1].flags = 2;
        pad.publish(two, send);
        assert(reports.size() == 2 && pad.delivered.slots[0].down() && !pad.delivered.slots[0].palm());
        assert(pad.delivered.slots[1].down() && pad.delivered.slots[1].palm());
        auto d1 = decode(reports.back(), 2, 1, false);
        assert(d1[0].identity == fingerIdentity[0] && d1[0].state == 4);
        assert(d1[1].identity == palmIdentity && d1[1].state == 4);
        // Slot 0 keeps tracking while slot 1 stays marked as palm (not double-counted).
        two.slots[0].x = 320;
        pad.publish(two, send);
        assert(reports.size() == 3 && pad.delivered.slots[0].x == 320);
        auto d2 = decode(reports.back(), 2, 2, false);
        assert(d2[0].x == 320 - midX && d2[0].identity == fingerIdentity[0]);
        assert(d2[1].identity == palmIdentity && d2[1].state == 4);
        // Lifting slot 1 emits phase 7 with palm identity while slot 0 remains down.
        two.slots[1].flags = 0;
        pad.publish(two, send);
        auto d3 = decode(reports.back(), 2, 3, false);
        assert(d3[0].state == 4 && d3[0].identity == fingerIdentity[0]);
        assert(d3[1].state == 7 && d3[1].identity == palmIdentity);
        pad.publish(Contacts{}, send);
        assert(!pad.delivered.occupied());
    }
    // 4. Single-slot 3 -> 2 -> 3 glitch recovers seamlessly without lifting, and a click survives it.
    {
        Trackpad pad{};
        std::vector<InputReport> reports;
        auto send = [&](const Contacts &last, const Contacts &now) {
            InputReport r{};
            r.encode(last, now, cover, reports.size());
            reports.push_back(r);
            return true;
        };
        Contacts c{};
        c.slots[0] = {400, 400, 3};
        pad.publish(c, send);
        assert(decode(reports.back(), 1, 0, false)[0].identity == fingerIdentity[0]);
        // A flat thumb can be marked as a palm while it presses the switch.
        c.slots[0].flags = 2;
        c.buttons = 1;
        pad.publish(c, send);
        assert(pad.delivered.buttons == 1);
        auto dp = decode(reports.back(), 1, 1, true);
        assert(dp[0].state == 4 && dp[0].identity == palmIdentity);
        // Confidence returns without lifting: identity returns to fingerIdentity[0].
        c.slots[0].flags = 3;
        c.buttons = 0;
        pad.publish(c, send);
        auto dr = decode(reports.back(), 1, 2, false);
        assert(dr[0].state == 4 && dr[0].identity == fingerIdentity[0]);
        // A click already held before turning palm is preserved.
        c.buttons = 1;
        pad.publish(c, send);
        assert(pad.delivered.buttons == 1);
        c.slots[0].flags = 2;
        pad.publish(c, send);
        assert(pad.delivered.buttons == 1 && decode(reports.back(), 1, 4, true)[0].identity == palmIdentity);
    }
    // 5. A lost lift after mid-stroke palm still triggers heartbeat recovery and clears cleanly.
    {
        Trackpad pad{};
        std::vector<InputReport> reports;
        auto send = [&](const Contacts &last, const Contacts &now) {
            InputReport r{};
            r.encode(last, now, cover, reports.size());
            reports.push_back(r);
            return true;
        };
        auto &c = pad.raw;
        c.slots[0] = {400, 400, 3};
        pad.publish(c, send);
        c.slots[0].flags = 2;
        pad.publish(c, send);
        assert(pad.occupied() && pad.delivered.slots[0].palm());
        assert(!pad.shouldReleaseOnHeartbeat(1000, 1500));
        pad.onRxError();
        assert(pad.shouldReleaseOnHeartbeat(1000, 1250));
        pad.release(send);
        assert(!pad.delivered.occupied() && !c.occupied() && !pad.rxErr);
        auto dl = decode(reports.back(), 1, 2, false);
        assert(dl[0].state == 7 && dl[0].identity == palmIdentity);
        c.slots[1] = {500, 500, 3};
        pad.publish(c, send);
        assert(pad.delivered.slots[1].down() && !pad.delivered.slots[1].palm());
    }
}

static void thumb() {
    std::vector<unsigned> told;
    unsigned ms = 0;
    Trackpad pad{};
    auto send = [&](const Contacts &last, const Contacts &now) {
        InputReport r{};
        r.encode(last, now, cover, ms++);
        told.assign(Contacts::slotCount, 0);
        for (unsigned n = 12; n < r.length; n += 9) told[bits(r.bytes + n, 64, 4) - 1] = bits(r.bytes + n, 26, 3);
        return true;
    };
    using Told = std::vector<unsigned>;
    Contacts f{};
    auto put = [&](unsigned slot, unsigned x, unsigned y, unsigned flags = 3) {
        f.slots[slot] = {uint16_t(x), uint16_t(y), uint8_t(flags)};
        pad.publish(f, send);
    };
    // Below four fingers that land near each other nothing is told apart: two scroll, three swipe.
    put(0, 900, 1000);
    put(1, 1200, 500);
    put(2, 1500, 450);
    assert((told == Told{2, 3, 4, 0, 0}));
    // The fourth makes the lowest the thumb, whichever landed first, and only one is.
    put(3, 1800, 600);
    assert((told == Told{1, 3, 4, 5, 0}));
    // It stays that one when the fingers pass it, when a fifth lands lower, and while they lift.
    put(3, 1800, 1300);
    put(4, 2000, 1500);
    assert((told == Told{1, 3, 4, 5, 2}));
    put(4, 2000, 1500, 0);
    put(3, 1800, 1300, 0);
    put(2, 1500, 450, 0);
    put(1, 1200, 500, 0);
    assert((told == Told{1, 3, 0, 0, 0}));
    put(0, 900, 1000, 0);
    assert((told == Told{1, 0, 0, 0, 0}));
    put(0, 900, 1000);
    assert((told == Told{2, 0, 0, 0, 0}));
    // A palm is not counted and is not the thumb.
    put(1, 1200, 500);
    put(2, 1500, 450);
    put(3, 1800, 1600);
    assert(told[3] == 1);
    put(3, 1800, 1600, 2);
    assert((told == Told{2, 3, 4, palmIdentity, 0}));
    // A thumb that lifts hands over when four are down again.
    put(3, 1800, 1600, 0);
    put(3, 1800, 100);
    assert((told == Told{1, 3, 4, 5, 0}));

    // Two fingers that land far apart up and down pinch: the lower is the thumb, also when it lands first or passes the other.
    const auto far = unsigned(thumbApart);
    f = {};
    pad.publish(f, send);
    put(0, 900, 1200);
    put(1, 1900, 1200 - far);
    assert((told == Told{1, 3, 0, 0, 0}));
    put(0, 1300, 500);
    assert((told == Told{1, 3, 0, 0, 0}));
    f = {};
    pad.publish(f, send);
    // A little closer they scroll, and go on doing so when they move apart.
    put(0, 900, 1200);
    put(1, 1200, 1201 - far);
    assert((told == Told{2, 3, 0, 0, 0}));
    put(1, 1200, 100);
    assert((told == Told{2, 3, 0, 0, 0}));
    f = {};
    pad.publish(f, send);
    // A thumb that rests stays one while two fingers scroll.
    put(2, 800, 1500);
    put(0, 1300, 700);
    put(1, 1600, 650);
    assert((told == Told{2, 3, 1, 0, 0}));
}

int main() {
    static_assert(Surface::hundredthsOfMillimetre(1,3) == 33);
    static_assert(Surface::hundredthsOfMillimetre(2,3) == 67);
    lifecycle();
    input();
    features();
    surfaceCorners();
    descriptor();
    clockAndHeartbeat();
    palmRejection();
    thumb();
    puts("MT2 five-slot input, USB descriptor, feature handshake and bounds PASS");
}
