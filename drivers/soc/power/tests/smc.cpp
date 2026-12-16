// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host tests for the AppleSMC CHLS wire contract in SmcChargeLimit.h.
#include "SmcChargeLimit.h"
#include <assert.h>
#include <initializer_list>
#include <stdio.h>

using namespace erhaipower;

static SmcKeyData request(uint32_t key, uint8_t command, uint8_t first = 0, uint8_t second = 0,
                          uint32_t dataSize = 0) {
    SmcKeyData in = {};
    in.key = key;
    in.data8 = command;
    in.dataSize = dataSize;
    in.bytes[0] = first;
    in.bytes[1] = second;
    return in;
}

static void testDecode() {
    for (unsigned limit : {0u, 55u, 80u, 99u, 100u}) assert(validSmcChargeLimit(limit));
    for (unsigned limit : {1u, 50u, 54u, 101u, 255u}) assert(!validSmcChargeLimit(limit));

    const SmcChargeLimit zero = decodeSmcChargeLimit(0, 0x01);
    assert(zero.valid && zero.limit == 0 && zero.flags == 0x01);
    const SmcChargeLimit mid = decodeSmcChargeLimit(80, 0x02);
    assert(mid.valid && mid.limit == 80 && mid.flags == 0x02);
    const SmcChargeLimit full = decodeSmcChargeLimit(100, 0x04);
    assert(full.valid && full.limit == 100 && full.flags == 0x04);
    for (uint8_t bad : {uint8_t(54), uint8_t(101), uint8_t(0xff)}) {
        const SmcChargeLimit invalid = decodeSmcChargeLimit(bad, 0x07);
        assert(!invalid.valid && invalid.limit == 0 && invalid.flags == 0x07);
    }

    for (unsigned limit : {0u, 55u, 80u, 100u}) {
        for (uint8_t flags : {uint8_t(0), uint8_t(1), uint8_t(2), uint8_t(4), uint8_t(0xff)}) {
            const SmcChargeState state = unpackSmcChargeState(packSmcChargeState(limit, flags));
            assert(state.limit == limit && state.flags == flags);
        }
    }
}

static void testOpen() {
    assert(smcOpenStatus(1, true, true, true) == SmcOpenStatus::Allowed);
    assert(smcOpenStatus(1, true, true, false) == SmcOpenStatus::NotPrivileged);
    assert(smcOpenStatus(1, true, false, true) == SmcOpenStatus::NotPrivileged);
    assert(smcOpenStatus(1, false, true, true) == SmcOpenStatus::NotPrivileged);
    assert(smcOpenStatus(1, false, false, false) == SmcOpenStatus::NotPrivileged);
    assert(smcOpenStatus(0, true, true, true) == SmcOpenStatus::Unsupported);
    assert(smcOpenStatus(2, true, true, true) == SmcOpenStatus::Unsupported);
}

static void testWire() {
    uint8_t raw[0x50] = {};
    raw[0x00] = 0x53;
    raw[0x01] = 0x4c;
    raw[0x02] = 0x48;
    raw[0x03] = 0x43;
    raw[0x2a] = 9;
    uint8_t out[0x50] = {};
    SmcEndpointArgs a;
    a.selector = 2;
    a.input = raw;
    a.inputSize = sizeof raw;
    a.output = out;
    a.outputSize = sizeof out;
    SmcEndpointResult r = smcEndpointCall(a, 80, 0x02);
    assert(r.status == SmcCallStatus::Ok && !r.apply && r.outputSize == 0x50);
    assert(out[0x28] == 0 && out[0x1c] == 2);

    raw[0x2a] = 6;
    raw[0x1c] = 2;
    raw[0x30] = 85;
    raw[0x31] = 4;
    r = smcEndpointCall(a, 80, 0x02);
    assert(r.status == SmcCallStatus::Ok && r.apply && r.value.limit == 85 && r.value.flags == 4);
    assert(out[0x28] == 0);
}

static void testProtocol() {
    SmcKeyData in, out;
    SmcCallResult r;

    in = request(kSmcKeyChls, kSmcCmdReadKeyInfo);
    r = smcCall(in, 80, 0x02, out);
    assert(r.status == SmcCallStatus::Ok && !r.apply);
    assert(out.key == kSmcKeyChls && out.data8 == kSmcCmdReadKeyInfo);
    assert(out.result == kSmcResultOk && out.dataSize == 2);
    assert(out.bytes[0] == 0 && out.bytes[1] == 0);

    in = request(kSmcKeyChls, kSmcCmdReadBytes);
    in.bytes[2] = 0xaa;
    in.bytes[31] = 0x55;
    r = smcCall(in, 80, 0x02, out);
    assert(r.status == SmcCallStatus::Ok && !r.apply && out.result == kSmcResultOk && out.dataSize == 2);
    assert(out.bytes[0] == 80 && out.bytes[1] == 0x02 && out.bytes[2] == 0 && out.bytes[31] == 0);
    r = smcCall(in, 100, 0x00, out);
    assert(r.status == SmcCallStatus::Ok && out.bytes[0] == 100 && out.bytes[1] == 0x00);
    r = smcCall(in, 0, 0x01, out);
    assert(r.status == SmcCallStatus::Ok && out.bytes[0] == 0 && out.bytes[1] == 0x01);

    in = request(kSmcKeyChls, kSmcCmdWriteBytes, 80, 0x02, 2);
    r = smcCall(in, 0, 0, out);
    assert(r.status == SmcCallStatus::Ok && r.apply && out.result == kSmcResultOk);
    assert(r.value.valid && r.value.limit == 80 && r.value.flags == 0x02);
    in = request(kSmcKeyChls, kSmcCmdWriteBytes, 100, 0x00, 2);
    r = smcCall(in, 80, 0x02, out);
    assert(r.status == SmcCallStatus::Ok && r.apply && r.value.limit == 100);
    in = request(kSmcKeyChls, kSmcCmdWriteBytes, 0, 0x01, 2);
    r = smcCall(in, 80, 0x02, out);
    assert(r.status == SmcCallStatus::Ok && r.apply && r.value.limit == 0 && r.value.flags == 0x01);

    for (uint8_t bad : {uint8_t(54), uint8_t(101), uint8_t(0xff)}) {
        in = request(kSmcKeyChls, kSmcCmdWriteBytes, bad, 0x07, 2);
        r = smcCall(in, 80, 0x02, out);
        assert(r.status == SmcCallStatus::BadArgument && !r.apply);
    }
    for (uint32_t size : {0u, 1u, 3u, 32u}) {
        in = request(kSmcKeyChls, kSmcCmdWriteBytes, 80, 0x02, size);
        r = smcCall(in, 80, 0x02, out);
        assert(r.status == SmcCallStatus::BadArgument && !r.apply);
    }

    in = request(smcFourCC('T', 'C', '0', 'D'), kSmcCmdReadKeyInfo);
    r = smcCall(in, 80, 0x02, out);
    assert(r.status == SmcCallStatus::Ok && !r.apply && out.result == kSmcResultNotFound);

    in = request(kSmcKeyChls, 7);
    r = smcCall(in, 80, 0x02, out);
    assert(r.status == SmcCallStatus::Unsupported && !r.apply);
}

static void testEndpoint() {
    SmcKeyData in = request(kSmcKeyChls, kSmcCmdReadKeyInfo);
    SmcKeyData out = {};
    SmcEndpointResult r;
    SmcEndpointArgs a;
    a.selector = 2;
    a.input = &in;
    a.inputSize = sizeof in;
    a.output = &out;
    a.outputSize = sizeof out;

    a.selector = 0;
    a.inputSize = 0;
    a.outputSize = 0;
    a.output = nullptr;
    r = smcEndpointCall(a, 80, 0x02);
    assert(r.status == SmcCallStatus::Ok && r.outputSize == 0 && !r.apply);
    a.selector = 1;
    r = smcEndpointCall(a, 80, 0x02);
    assert(r.status == SmcCallStatus::Ok && r.outputSize == 0 && !r.apply);

    a.input = &in;
    a.inputSize = sizeof in;
    r = smcEndpointCall(a, 80, 0x02);
    assert(r.status == SmcCallStatus::BadArgument);
    a.output = &out;
    a.outputSize = sizeof out;
    r = smcEndpointCall(a, 80, 0x02);
    assert(r.status == SmcCallStatus::BadArgument);

    a.selector = 2;
    a.input = &in;
    a.inputSize = sizeof in;
    a.output = &out;
    a.outputSize = sizeof out;
    a.scalarInputCount = 1;
    r = smcEndpointCall(a, 80, 0x02);
    assert(r.status == SmcCallStatus::BadArgument);
    a.scalarInputCount = 0;
    a.scalarOutputCount = 1;
    r = smcEndpointCall(a, 80, 0x02);
    assert(r.status == SmcCallStatus::BadArgument);
    a.scalarOutputCount = 0;
    a.hasInputDescriptor = true;
    r = smcEndpointCall(a, 80, 0x02);
    assert(r.status == SmcCallStatus::BadArgument);
    a.hasInputDescriptor = false;
    a.hasOutputDescriptor = true;
    r = smcEndpointCall(a, 80, 0x02);
    assert(r.status == SmcCallStatus::BadArgument);
    a.hasOutputDescriptor = false;
    a.active = false;
    r = smcEndpointCall(a, 80, 0x02);
    assert(r.status == SmcCallStatus::BadArgument);
    a.active = true;

    a.selector = 3;
    r = smcEndpointCall(a, 80, 0x02);
    assert(r.status == SmcCallStatus::Unsupported);

    a.selector = 2;
    a.input = nullptr;
    r = smcEndpointCall(a, 80, 0x02);
    assert(r.status == SmcCallStatus::BadArgument);
    a.input = &in;
    a.inputSize = uint32_t(sizeof in - 1);
    r = smcEndpointCall(a, 80, 0x02);
    assert(r.status == SmcCallStatus::BadArgument);
    a.inputSize = sizeof in;
    a.output = nullptr;
    r = smcEndpointCall(a, 80, 0x02);
    assert(r.status == SmcCallStatus::BadArgument);
    a.output = &out;
    a.outputSize = uint32_t(sizeof out - 1);
    r = smcEndpointCall(a, 80, 0x02);
    assert(r.status == SmcCallStatus::BadArgument);
    a.outputSize = uint32_t(sizeof out + 16);
    r = smcEndpointCall(a, 80, 0x02);
    assert(r.status == SmcCallStatus::BadArgument);
    a.outputSize = sizeof out;

    out = {};
    r = smcEndpointCall(a, 80, 0x02);
    assert(r.status == SmcCallStatus::Ok && r.outputSize == sizeof out && !r.apply);
    assert(out.result == kSmcResultOk && out.dataSize == 2);

    in = request(kSmcKeyChls, kSmcCmdReadBytes);
    out = {};
    r = smcEndpointCall(a, 80, 0x02);
    assert(r.status == SmcCallStatus::Ok && r.outputSize == sizeof out);
    assert(out.bytes[0] == 80 && out.bytes[1] == 0x02);

    in = request(kSmcKeyChls, kSmcCmdWriteBytes, 90, 0x04, 2);
    out = {};
    r = smcEndpointCall(a, 80, 0x02);
    assert(r.status == SmcCallStatus::Ok && r.apply && r.value.limit == 90 && r.value.flags == 0x04);
    assert(r.outputSize == 0x50 && out.result == kSmcResultOk);

    in = request(kSmcKeyChls, 7);
    r = smcEndpointCall(a, 80, 0x02);
    assert(r.status == SmcCallStatus::Unsupported);
}

int main() {
    testDecode();
    testOpen();
    testWire();
    testProtocol();
    testEndpoint();
    puts("AppleSMC CHLS: decode, entitlement gate and 0x50-byte endpoint protocol ok");
    return 0;
}
