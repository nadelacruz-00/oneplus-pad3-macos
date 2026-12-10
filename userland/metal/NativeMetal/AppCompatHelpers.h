// SPDX-License-Identifier: MIT
// Copyright (c) 2026, Leo Zhang.
// Origin: https://github.com/lenzhang/UniXNU-xiaomipad8pro 223b22cc (tooling/metal/turnip-a830/frontend/{0016,0019})
// Pure-C++ helpers for app image classification (MTLGPUFamilyMac2) and 0xCAFEBABE fat metallib AIR slice lookup.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <string>

static inline uint32_t nbBe32(const uint8_t *p)
{
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

static inline uint32_t nbLe32(const uint8_t *p)
{
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

static inline uint64_t nbLe64(const uint8_t *p)
{
    return static_cast<uint64_t>(nbLe32(p)) | (static_cast<uint64_t>(nbLe32(p + 4)) << 32);
}

// App's own image: outside system paths (/System, /usr except /usr/local, /bin, /sbin, /Library/Apple) and plugin paths.
static inline bool nbIsAppImagePath(const char *path)
{
    if (!path || path[0] != '/')
        return false;
    if (strncmp(path, "/usr/local/", 11) == 0)
        return true;
    static const char *const kSystemPrefixes[] = {
        "/System/", "/usr/", "/bin/", "/sbin/", "/Library/Apple/", "/private/var/ngpu/", "/var/ngpu/",
    };
    for (const char *prefix : kSystemPrefixes) {
        if (strncmp(path, prefix, strlen(prefix)) == 0)
            return false;
    }
    return true;
}

enum class NbFatStatus {
    NotFat,
    FoundAir,
    NoAirSlice,
};

// Walk a 0xCAFEBABE fat metallib container with bounds checks, returning the AIR slice (CPU_TYPE_AIR 0x01000017),
// unwrapping a Mach-O 64 (0xFEEDFACF) __TEXT,__metallib section when present.
static inline NbFatStatus nbFindAirSlice(const uint8_t *bytes, size_t size,
                                         const uint8_t **outSlice, size_t *outSize,
                                         std::string *diag = nullptr)
{
    static const uint32_t kCpuTypeAir = 0x01000017u;
    static const uint32_t kMachOMagic64 = 0xfeedfacfu;
    static const uint32_t kLcSegment64 = 0x19u;
    static const size_t kMachOHeader64Size = 32u;
    static const size_t kSeg64Size = 72u;
    static const size_t kSect64Size = 80u;

    *outSlice = bytes;
    *outSize = size;
    if (!bytes || size < 8 || bytes[0] != 0xca || bytes[1] != 0xfe || bytes[2] != 0xba || bytes[3] != 0xbe)
        return NbFatStatus::NotFat;

    const uint32_t count = nbBe32(bytes + 4);
    if (count > (size - 8) / 20) {
        if (diag)
            *diag = "fat metallib header count exceeds file length";
        *outSlice = nullptr;
        *outSize = 0;
        return NbFatStatus::NoAirSlice;
    }

    for (uint32_t k = 0; k < count; ++k) {
        const uint8_t *arch = bytes + 8 + static_cast<size_t>(k) * 20;
        if (nbBe32(arch) != kCpuTypeAir)
            continue;
        const uint64_t offset = nbBe32(arch + 8);
        const uint64_t length = nbBe32(arch + 12);
        if (offset > size || length > size - offset) {
            if (diag)
                *diag = "fat metallib AIR slice out of bounds";
            *outSlice = nullptr;
            *outSize = 0;
            return NbFatStatus::NoAirSlice;
        }
        const uint8_t *slice = bytes + offset;
        if (length >= 4 && nbLe32(slice) == kMachOMagic64) {
            if (length < kMachOHeader64Size) {
                if (diag)
                    *diag = "fat metallib Mach-O AIR slice truncated";
                *outSlice = nullptr;
                *outSize = 0;
                return NbFatStatus::NoAirSlice;
            }
            uint32_t at = static_cast<uint32_t>(kMachOHeader64Size);
            const uint32_t ncmds = nbLe32(slice + 16);
            for (uint32_t seen = 0; seen < ncmds && length - at >= 8; ++seen) {
                const uint32_t cmd = nbLe32(slice + at);
                const uint32_t cmdSize = nbLe32(slice + at + 4);
                if (cmdSize < 8 || cmdSize > length - at)
                    break;
                if (cmd == kLcSegment64 && cmdSize >= kSeg64Size) {
                    const uint32_t nsects = nbLe32(slice + at + 64);
                    for (uint32_t s = 0; s < nsects; ++s) {
                        const uint32_t sectionAt = at + static_cast<uint32_t>(kSeg64Size) +
                                                   s * static_cast<uint32_t>(kSect64Size);
                        if (cmdSize - static_cast<uint32_t>(kSeg64Size) <
                                static_cast<uint64_t>(s + 1) * kSect64Size ||
                            length - sectionAt < kSect64Size)
                            break;
                        if (strncmp(reinterpret_cast<const char *>(slice + sectionAt), "__metallib", 16) == 0 &&
                            strncmp(reinterpret_cast<const char *>(slice + sectionAt + 16), "__TEXT", 16) == 0) {
                            const uint64_t secOff = nbLe32(slice + sectionAt + 48);
                            const uint64_t secLen = nbLe64(slice + sectionAt + 40);
                            if (secOff > length || secLen > length - secOff || secLen == 0) {
                                if (diag)
                                    *diag = "fat metallib __metallib section out of bounds";
                                *outSlice = nullptr;
                                *outSize = 0;
                                return NbFatStatus::NoAirSlice;
                            }
                            *outSlice = slice + secOff;
                            *outSize = static_cast<size_t>(secLen);
                            return NbFatStatus::FoundAir;
                        }
                    }
                }
                at += cmdSize;
            }
            if (diag)
                *diag = "fat metallib Mach-O AIR slice lacks __TEXT,__metallib";
            *outSlice = nullptr;
            *outSize = 0;
            return NbFatStatus::NoAirSlice;
        }
        *outSlice = slice;
        *outSize = static_cast<size_t>(length);
        return NbFatStatus::FoundAir;
    }

    if (diag)
        *diag = "fat metallib has no AIR slice";
    *outSlice = nullptr;
    *outSize = 0;
    return NbFatStatus::NoAirSlice;
}
