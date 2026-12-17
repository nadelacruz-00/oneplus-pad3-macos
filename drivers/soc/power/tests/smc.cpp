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
    for (uint32_t type : {0u, 1u}) {
        assert(validSmcClientType(type));
        assert(smcOpenStatus(type, true, true, true) == SmcOpenStatus::Allowed);
        assert(smcOpenStatus(type, true, true, false) == SmcOpenStatus::NotPrivileged);
        assert(smcOpenStatus(type, true, false, true) == SmcOpenStatus::NotPrivileged);
        assert(smcOpenStatus(type, false, true, true) == SmcOpenStatus::NotPrivileged);
        assert(smcOpenStatus(type, false, false, false) == SmcOpenStatus::NotPrivileged);
    }
    for (uint32_t bad : {2u, 3u, 0xffffffffu}) {
        assert(!validSmcClientType(bad));
        assert(smcOpenStatus(bad, true, true, true) == SmcOpenStatus::Unsupported);
    }
}

static bool allBytesEqual(const uint8_t *buf, size_t begin, size_t end, uint8_t value) {
    for (size_t i = begin; i < end; ++i)
        if (buf[i] != value) return false;
    return true;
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
    assert(r.outputSize == 0x50 && out[0x28] == 0);

    // 0xa8 (168-byte) wire format used by libSMC and powerd's extended helper.
    uint8_t rawV2[0xa8] = {};
    uint8_t outV2[0xa8] = {};
    a.input = rawV2;
    a.inputSize = sizeof rawV2;
    a.output = outV2;
    a.outputSize = sizeof outV2;

    for (uint32_t idx : {0u, 1u, 0xffffffffu}) {
        memset(rawV2, 0, sizeof rawV2);
        if (idx == 1u) {
            rawV2[0x00] = 0x53;
            rawV2[0x01] = 0x4c;
            rawV2[0x02] = 0x48;
            rawV2[0x03] = 0x43;
            rawV2[0x1c] = 2;
        }
        rawV2[0x2a] = kSmcCmdGetKeyFromIndex;
        memcpy(&rawV2[0x2c], &idx, sizeof idx);
        memset(outV2, 0xaa, sizeof outV2);
        r = smcEndpointCall(a, 80, 0x02);
        assert(r.status == SmcCallStatus::Ok && !r.apply && r.outputSize == 0xa8);
        assert(allBytesEqual(outV2, 0x00, 0x04, 0));
        assert(allBytesEqual(outV2, 0x1c, 0x20, 0));
        assert(outV2[0x28] == kSmcResultKeyIndexOutOfBounds && outV2[0x2a] == kSmcCmdGetKeyFromIndex);
        assert(allBytesEqual(outV2, 0x30, sizeof outV2, 0));
    }

    // 0xa8 CHLS READ_KEYINFO, READ_BYTES, WRITE_BYTES, and unknown sensor keys.
    memset(rawV2, 0, sizeof rawV2);
    rawV2[0x00] = 0x53;
    rawV2[0x01] = 0x4c;
    rawV2[0x02] = 0x48;
    rawV2[0x03] = 0x43;
    rawV2[0x2a] = kSmcCmdReadKeyInfo;
    memset(outV2, 0xaa, sizeof outV2);
    r = smcEndpointCall(a, 80, 0x02);
    assert(r.status == SmcCallStatus::Ok && !r.apply && r.outputSize == 0xa8);
    assert(outV2[0x28] == kSmcResultOk && outV2[0x1c] == 2);
    assert(allBytesEqual(outV2, 0x30, sizeof outV2, 0));

    rawV2[0x2a] = kSmcCmdReadBytes;
    memset(outV2, 0xaa, sizeof outV2);
    r = smcEndpointCall(a, 80, 0x02);
    assert(r.status == SmcCallStatus::Ok && !r.apply && r.outputSize == 0xa8);
    assert(outV2[0x28] == kSmcResultOk && outV2[0x1c] == 2 && outV2[0x30] == 80 && outV2[0x31] == 0x02);
    assert(allBytesEqual(outV2, 0x32, sizeof outV2, 0));

    rawV2[0x2a] = kSmcCmdWriteBytes;
    rawV2[0x1c] = 2;
    rawV2[0x30] = 90;
    rawV2[0x31] = 0x04;
    memset(outV2, 0xaa, sizeof outV2);
    r = smcEndpointCall(a, 80, 0x02);
    assert(r.status == SmcCallStatus::Ok && r.apply && r.value.limit == 90 && r.value.flags == 0x04);
    assert(r.outputSize == 0xa8 && outV2[0x28] == kSmcResultOk);
    assert(allBytesEqual(outV2, 0x30, sizeof outV2, 0));

    // 0xa8 CHLS WRITE_BYTES with invalid dataSize (120) must fail and leave output untouched.
    rawV2[0x1c] = 120;
    memset(outV2, 0xaa, sizeof outV2);
    r = smcEndpointCall(a, 80, 0x02);
    assert(r.status == SmcCallStatus::BadArgument && !r.apply);
    assert(allBytesEqual(outV2, 0, sizeof outV2, 0xaa));

    // Unknown sensor keys (e.g. SAQz, RPlt) return 0x84 NotFound with zeroed payload.
    for (uint32_t key : {smcFourCC('S', 'A', 'Q', 'z'), smcFourCC('R', 'P', 'l', 't')}) {
        memset(rawV2, 0, sizeof rawV2);
        memcpy(&rawV2[0x00], &key, sizeof key);
        rawV2[0x2a] = kSmcCmdReadKeyInfo;
        memset(outV2, 0xaa, sizeof outV2);
        r = smcEndpointCall(a, 80, 0x02);
        assert(r.status == SmcCallStatus::Ok && !r.apply && r.outputSize == 0xa8);
        assert(outV2[0x28] == kSmcResultNotFound && allBytesEqual(outV2, 0x30, sizeof outV2, 0));
    }

    // In-place aliased 0xa8 buffer (input == output).
    memset(outV2, 0xaa, sizeof outV2);
    memset(outV2, 0, 0x30);
    outV2[0x00] = 0x53;
    outV2[0x01] = 0x4c;
    outV2[0x02] = 0x48;
    outV2[0x03] = 0x43;
    outV2[0x2a] = kSmcCmdReadBytes;
    a.input = outV2;
    a.output = outV2;
    r = smcEndpointCall(a, 75, 0x01);
    assert(r.status == SmcCallStatus::Ok && !r.apply && r.outputSize == 0xa8);
    assert(outV2[0x28] == kSmcResultOk && outV2[0x30] == 75 && outV2[0x31] == 0x01);
    assert(allBytesEqual(outV2, 0x32, sizeof outV2, 0));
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

    for (uint32_t key : {0u, kSmcKeyChls}) {
        for (uint32_t idx : {0u, 1u, 0xffffffffu}) {
            in = request(key, kSmcCmdGetKeyFromIndex, 0, 0, 2);
            in.data32 = idx;
            r = smcCall(in, 80, 0x02, out);
            assert(r.status == SmcCallStatus::Ok && !r.apply);
            assert(out.key == 0 && out.dataSize == 0 && out.data8 == kSmcCmdGetKeyFromIndex);
            assert(out.result == kSmcResultKeyIndexOutOfBounds);
        }
    }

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

    // Asymmetric 0x50 / 0xa8 sizes and out-of-range 0xa8 sizes must fail without touching output.
    uint8_t inV2[kSmcKeyDataV2Bytes] = {};
    uint8_t outV2[kSmcKeyDataV2Bytes] = {};
    SmcKeyData validIn = request(kSmcKeyChls, kSmcCmdReadKeyInfo);
    memcpy(inV2, &validIn, sizeof validIn);

    memset(outV2, 0xaa, sizeof outV2);
    a.input = &validIn;
    a.inputSize = kSmcKeyDataBytes;
    a.output = outV2;
    a.outputSize = kSmcKeyDataV2Bytes;
    r = smcEndpointCall(a, 80, 0x02);
    assert(r.status == SmcCallStatus::BadArgument && allBytesEqual(outV2, 0, sizeof outV2, 0xaa));

    memset(outV2, 0xaa, sizeof outV2);
    a.input = inV2;
    a.inputSize = kSmcKeyDataV2Bytes;
    a.output = outV2;
    a.outputSize = kSmcKeyDataBytes;
    r = smcEndpointCall(a, 80, 0x02);
    assert(r.status == SmcCallStatus::BadArgument && allBytesEqual(outV2, 0, sizeof outV2, 0xaa));

    for (uint32_t badSize : {kSmcKeyDataV2Bytes - 1, kSmcKeyDataV2Bytes + 1}) {
        memset(outV2, 0xaa, sizeof outV2);
        a.inputSize = badSize;
        a.outputSize = badSize;
        r = smcEndpointCall(a, 80, 0x02);
        assert(r.status == SmcCallStatus::BadArgument && allBytesEqual(outV2, 0, sizeof outV2, 0xaa));
    }

    SmcKeyData badCmd = request(kSmcKeyChls, 7);
    memcpy(inV2, &badCmd, sizeof badCmd);
    memset(outV2, 0xaa, sizeof outV2);
    a.inputSize = kSmcKeyDataV2Bytes;
    a.outputSize = kSmcKeyDataV2Bytes;
    r = smcEndpointCall(a, 80, 0x02);
    assert(r.status == SmcCallStatus::Unsupported && allBytesEqual(outV2, 0, sizeof outV2, 0xaa));
}

int main() {
    testDecode();
    testOpen();
    testWire();
    testProtocol();
    testEndpoint();
    puts("AppleSMC CHLS: decode, entitlement gate and 0x50/0xa8-byte endpoint protocol ok");
    return 0;
}
