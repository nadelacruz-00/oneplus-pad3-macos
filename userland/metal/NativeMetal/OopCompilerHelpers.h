// SPDX-License-Identifier: MIT
// Copyright (c) 2026, Leo Zhang.
// Origin: https://github.com/lenzhang/UniXNU-xiaomipad8pro 223b22cc (tooling/metal/turnip-a830/frontend/0021-frontend-oop-compiler-xpc.patch)
// Pure-C++ helpers for out-of-process MTLCompilerService XPC requests and reply parsing.
#pragma once

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <string>

static inline std::string nbStripModulesCachePath(const std::string &arguments)
{
    std::string out;
    size_t i = 0;
    const size_t n = arguments.size();
    while (i < n) {
        while (i < n && arguments[i] == ' ')
            ++i;
        if (i >= n)
            break;
        const size_t start = i;
        bool inQuotes = false;
        while (i < n) {
            const char c = arguments[i];
            if (c == '\\' && i + 1 < n) {
                i += 2;
                continue;
            }
            if (c == '"')
                inQuotes = !inQuotes;
            else if (c == ' ' && !inQuotes)
                break;
            ++i;
        }
        const std::string token = arguments.substr(start, i - start);
        const bool isModuleCache =
            token.rfind("-fmodules-cache-path=", 0) == 0 ||
            token.rfind("\"-fmodules-cache-path=", 0) == 0;
        if (!isModuleCache) {
            if (!out.empty())
                out += ' ';
            out += token;
        }
    }
    return out;
}

// MTLCompilerService indexes a 64-slot connection table (0..63) and terminates on indices >= 64.
static inline uint64_t nbCompilerConnectionId(pid_t pid, uint64_t generation)
{
    const uint64_t seed = pid > 0 ? static_cast<uint64_t>(pid) % 64u : 0u;
    const uint64_t offset = generation > 0 ? (generation - 1u) : 0u;
    return (seed + offset) % 64u;
}

static inline unsigned long nbExtractCompilerVersionFromCString(const char *strings, size_t size)
{
    static const char kPrefix[] = "/System/Library/PrivateFrameworks/MTLCompiler.framework/Versions/";
    static const char kSuffix[] = "/MTLCompiler";
    const size_t prefixLen = sizeof(kPrefix) - 1;
    const size_t suffixLen = sizeof(kSuffix) - 1;
    if (!strings || size <= prefixLen + suffixLen)
        return 0;
    for (size_t at = 0; at + prefixLen < size;) {
        const char *text = strings + at;
        const size_t length = strnlen(text, size - at);
        if (length > prefixLen + suffixLen &&
            strncmp(text, kPrefix, prefixLen) == 0 &&
            strcmp(text + length - suffixLen, kSuffix) == 0) {
            const char *verStart = text + prefixLen;
            const char *verEnd = text + length - suffixLen;
            bool allDigits = (verEnd > verStart);
            for (const char *p = verStart; p < verEnd; ++p) {
                if (*p < '0' || *p > '9') {
                    allDigits = false;
                    break;
                }
            }
            if (allDigits) {
                char *end = nullptr;
                const unsigned long ver = strtoul(verStart, &end, 10);
                if (ver > 0 && end == verEnd)
                    return ver;
            }
        }
        if (at + length >= size)
            break;
        at += length + 1;
    }
    return 0;
}

// Reply buffer layout: u32 header size at offset 8, u32 warnings size at offset 12, then header + warnings + metallib.
static inline bool nbParseCompilerReply(const uint8_t *reply, size_t length, uint32_t *headerOut, uint32_t *warningOut)
{
    if (!reply || length < 16 || !headerOut || !warningOut)
        return false;
    uint32_t header = 0;
    uint32_t warning = 0;
    memcpy(&header, reply + 8, sizeof(header));
    memcpy(&warning, reply + 12, sizeof(warning));
    if (static_cast<uint64_t>(header) + static_cast<uint64_t>(warning) > length)
        return false;
    *headerOut = header;
    *warningOut = warning;
    return true;
}
