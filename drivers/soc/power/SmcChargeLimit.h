// SPDX-License-Identifier: BSD-2-Clause-Patent
// AppleSMC CHLS (charge limit) wire contract and validation. macOS 27.3's
// powerd reads CHLS key info and writes [socLimit, flags] through the
// 0x50-byte SMCKeyData over selector 2. Pure code, so the protocol is
// covered by host tests.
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

constexpr uint32_t kSmcKeyDataBytes = 0x50;
constexpr uint32_t kSmcClientType = 1;
constexpr uint8_t kSmcCmdReadBytes = 5, kSmcCmdWriteBytes = 6, kSmcCmdReadKeyInfo = 9;
constexpr uint8_t kSmcResultOk = 0, kSmcResultNotFound = 0x84;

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
              offsetof(SmcKeyData, bytes) == 0x30, "AppleSMC SMCKeyData layout");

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

inline SmcOpenStatus smcOpenStatus(uint32_t type, bool socEntitlement, bool smcEntitlement, bool platformBinary) {
    if (type != kSmcClientType) return SmcOpenStatus::Unsupported;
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
// Unknown keys are SMC NotFound (0x84).
inline SmcCallResult smcCall(const SmcKeyData &in, unsigned currentLimit, uint8_t currentFlags,
                             SmcKeyData &out) {
    SmcCallResult result;
    out = {};
    out.key = in.key;
    out.data8 = in.data8;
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

// Selector 0/1 are powerd's open/close no-ops; selector 2 carries the
// 0x50-byte SMCKeyData. Kept pure so selector and size handling are tested.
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
    if (!args.input || args.inputSize != kSmcKeyDataBytes ||
        !args.output || args.outputSize != kSmcKeyDataBytes) {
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
    memcpy(args.output, &out, sizeof out);
    result.apply = call.apply;
    result.value = call.value;
    result.outputSize = sizeof out;
    return result;
}
}
