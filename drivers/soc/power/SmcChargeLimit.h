// SPDX-License-Identifier: BSD-2-Clause-Patent
// AppleSMC CHLS (charge limit) wire contract and validation. macOS 27.3's
// powerd and libSMC callers (including PerfPowerServices) send 0x50- or
// 0xa8-byte SMCKeyData structs over selector 2. Pure code, so the protocol
// is covered by host tests.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "ChargeModel.h"

namespace erhaipower {
constexpr uint32_t smcFourCC(char a, char b, char c, char d) {
    return (uint32_t(uint8_t(a)) << 24) | (uint32_t(uint8_t(b)) << 16) |
           (uint32_t(uint8_t(c)) << 8) | uint32_t(uint8_t(d));
}
constexpr uint32_t kSmcKeyChls = smcFourCC('C', 'H', 'L', 'S');

// macOS 27.3 libSMC.dylib (SMCOpenAppleSMC type 0, SMCKextCall 0xa8,
// SMCGetKeyFromIndex cmd 8 -> 0xb8) and powerd (type 1, 0x50 / 0xa8).
constexpr uint32_t kSmcKeyDataBytes = 0x50;
constexpr uint32_t kSmcKeyDataV2Bytes = 0xa8;
constexpr uint32_t kSmcLibClientType = 0, kSmcClientType = 1;
constexpr uint8_t kSmcCmdReadBytes = 5, kSmcCmdWriteBytes = 6, kSmcCmdGetKeyFromIndex = 8, kSmcCmdReadKeyInfo = 9;
constexpr uint8_t kSmcResultOk = 0, kSmcResultNotFound = 0x84, kSmcResultKeyIndexOutOfBounds = 0xb8;

struct SmcKeyData {
    uint32_t key;              // 0x00: the FourCC as a host-order number
    uint8_t vers[6];           // 0x04
    uint8_t reserved0[2];      // 0x0a
    uint8_t pLimit[16];        // 0x0c
    uint32_t dataSize;         // 0x1c
    uint32_t dataType;         // 0x20
    uint8_t dataAttributes;    // 0x24
    uint8_t reserved1[3];      // 0x25
    uint8_t result;            // 0x28
    uint8_t status;            // 0x29
    uint8_t data8;             // 0x2a
    uint8_t reserved2;         // 0x2b
    uint32_t data32;           // 0x2c
    uint8_t bytes[32];         // 0x30
};
static_assert(sizeof(SmcKeyData) == kSmcKeyDataBytes, "AppleSMC SMCKeyData size");
static_assert(offsetof(SmcKeyData, key) == 0x00 && offsetof(SmcKeyData, dataSize) == 0x1c &&
              offsetof(SmcKeyData, result) == 0x28 && offsetof(SmcKeyData, data8) == 0x2a &&
              offsetof(SmcKeyData, data32) == 0x2c && offsetof(SmcKeyData, bytes) == 0x30,
              "AppleSMC SMCKeyData layout");
static_assert(offsetof(SmcKeyData, bytes) + 120 == kSmcKeyDataV2Bytes, "AppleSMC 0xa8 SMCKeyData size");

struct SmcChargeLimit {
    bool valid = false;
    unsigned limit = 0;        // 0 or 55..100
    uint8_t flags = 0;         // CHLS byte 1, echoed by READ_BYTES; its policy bits are not applied
};

struct SmcChargeState {
    unsigned limit = 0;
    uint8_t flags = 0;
};

constexpr uint64_t packSmcChargeState(unsigned limit, uint8_t flags) {
    return uint64_t(limit) | (uint64_t(flags) << (sizeof(uint32_t) * 8));
}

constexpr SmcChargeState unpackSmcChargeState(uint64_t state) {
    SmcChargeState value;
    value.limit = unsigned(uint32_t(state));
    value.flags = uint8_t(state >> (sizeof(uint32_t) * 8));
    return value;
}

enum class SmcOpenStatus : uint8_t { Allowed, Unsupported, NotPrivileged };

constexpr bool validSmcClientType(uint32_t type) {
    return type == kSmcLibClientType || type == kSmcClientType;
}

inline SmcOpenStatus smcOpenStatus(uint32_t type, bool socEntitlement, bool smcEntitlement, bool platformBinary) {
    if (!validSmcClientType(type)) return SmcOpenStatus::Unsupported;
    return socEntitlement && smcEntitlement && platformBinary ? SmcOpenStatus::Allowed : SmcOpenStatus::NotPrivileged;
}

inline bool validSmcChargeLimit(unsigned percent) { return ChargeModel::validLimit(percent); }

inline SmcChargeLimit decodeSmcChargeLimit(uint8_t percent, uint8_t flags) {
    SmcChargeLimit value;
    value.flags = flags;
    if (!validSmcChargeLimit(percent)) return value;
    value.valid = true;
    value.limit = percent;
    return value;
}

enum class SmcCallStatus : uint8_t { Ok, BadArgument, Unsupported };

struct SmcCallResult {
    SmcCallStatus status = SmcCallStatus::Ok;
    bool apply = false;        // valid WRITE_BYTES: caller applies limit through the shared setter
    SmcChargeLimit value;      // decoded CHLS bytes for apply
};

// Selector 2 handler. `currentLimit` is the authoritative chargeLimit and
// `currentFlags` is the last accepted CHLS byte 1; READ_BYTES reports both.
// Key enumeration (GET_KEY_FROM_INDEX) returns 0xb8 (zero enumerated keys);
// unknown keys are SMC NotFound (0x84).
inline SmcCallResult smcCall(const SmcKeyData &in, unsigned currentLimit, uint8_t currentFlags,
                             SmcKeyData &out) {
    SmcCallResult result;
    out = {};
    out.data8 = in.data8;
    if (in.data8 == kSmcCmdGetKeyFromIndex) {
        out.result = kSmcResultKeyIndexOutOfBounds;
        return result;
    }
    out.key = in.key;
    out.dataSize = in.dataSize;
    if (in.key != kSmcKeyChls) {
        out.result = kSmcResultNotFound;
        return result;
    }
    if (in.data8 == kSmcCmdReadKeyInfo) {
        out.dataSize = 2;
        out.result = kSmcResultOk;
        return result;
    }
    if (in.data8 == kSmcCmdReadBytes) {
        out.dataSize = 2;
        out.bytes[0] = validSmcChargeLimit(currentLimit) ? uint8_t(currentLimit) : 0;
        out.bytes[1] = currentFlags;
        out.result = kSmcResultOk;
        return result;
    }
    if (in.data8 == kSmcCmdWriteBytes) {
        if (in.dataSize != 2) {
            result.status = SmcCallStatus::BadArgument;
            return result;
        }
        const SmcChargeLimit next = decodeSmcChargeLimit(in.bytes[0], in.bytes[1]);
        if (!next.valid) {
            result.status = SmcCallStatus::BadArgument;
            return result;
        }
        out.result = kSmcResultOk;
        result.apply = true;
        result.value = next;
        return result;
    }
    result.status = SmcCallStatus::Unsupported;
    return result;
}

struct SmcEndpointResult {
    SmcCallStatus status = SmcCallStatus::Ok;
    bool apply = false;
    SmcChargeLimit value;
    uint32_t outputSize = 0;
};

struct SmcEndpointArgs {
    uint32_t selector = 0;
    const void *input = nullptr;
    uint32_t inputSize = 0;
    void *output = nullptr;
    uint32_t outputSize = 0;
    uint32_t scalarInputCount = 0, scalarOutputCount = 0;
    bool hasInputDescriptor = false, hasOutputDescriptor = false;
    bool active = true;
};

// Selector 0/1 are open/close no-ops; selector 2 carries a matching 0x50- or
// 0xa8-byte SMCKeyData. Kept pure so selector and size handling are tested.
inline SmcEndpointResult smcEndpointCall(const SmcEndpointArgs &args, unsigned currentLimit, uint8_t currentFlags) {
    SmcEndpointResult result;
    if (!args.active || args.scalarInputCount || args.scalarOutputCount || args.hasInputDescriptor ||
        args.hasOutputDescriptor) {
        result.status = SmcCallStatus::BadArgument;
        return result;
    }
    if (args.selector == 0 || args.selector == 1) {
        if (args.inputSize || args.outputSize) result.status = SmcCallStatus::BadArgument;
        return result;
    }
    if (args.selector != 2) {
        result.status = SmcCallStatus::Unsupported;
        return result;
    }
    const bool validSize = args.inputSize == args.outputSize &&
                           (args.inputSize == kSmcKeyDataBytes || args.inputSize == kSmcKeyDataV2Bytes);
    if (!args.input || !args.output || !validSize) {
        result.status = SmcCallStatus::BadArgument;
        return result;
    }
    SmcKeyData in, out;
    memcpy(&in, args.input, sizeof in);
    const SmcCallResult call = smcCall(in, currentLimit, currentFlags, out);
    if (call.status != SmcCallStatus::Ok) {
        result.status = call.status;
        return result;
    }
    memset(args.output, 0, args.outputSize);
    memcpy(args.output, &out, sizeof out);
    result.apply = call.apply;
    result.value = call.value;
    result.outputSize = args.outputSize;
    return result;
}
}
