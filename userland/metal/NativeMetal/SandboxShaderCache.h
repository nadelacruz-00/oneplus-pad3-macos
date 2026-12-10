// SPDX-License-Identifier: MIT
// Origin: https://github.com/lenzhang/UniXNU-xiaomipad8pro 4c7c554fe66237eb57199c7452d1933d41e1916f
// Sandbox-permitted MTLCompilerService reply cache path selection, lossless 256-bit
// decimal library naming, and locked atomic temporary-file writes.
#pragma once

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>
#include <vector>

struct SandboxShaderCacheDir {
    std::string path;
    bool useMetalName;
    bool worldReadable;
};

inline bool sandboxShaderCacheValidOwner(const std::string &owner) {
    return !owner.empty() && owner.find('/') == std::string::npos &&
           owner != "." && owner != "..";
}

inline std::string sandboxShaderCacheTrimSlash(std::string dir) {
    while (dir.size() > 1 && dir.back() == '/')
        dir.pop_back();
    return dir;
}

inline std::vector<SandboxShaderCacheDir> sandboxShaderCacheDirectories(
    int systemCacheState,
    const std::string &cacheRoot,
    const std::string &sharedDir,
    const std::string &darwinUserCache,
    const std::string &owner,
    const std::string &legacyCachesDir) {
    std::vector<SandboxShaderCacheDir> dirs;
    auto add = [&](std::string path, bool useMetalName, bool worldReadable) {
        if (path.empty())
            return;
        path = sandboxShaderCacheTrimSlash(std::move(path));
        for (const auto &existing : dirs) {
            if (existing.path == path)
                return;
        }
        dirs.push_back({std::move(path), useMetalName, worldReadable});
    };

    // The process filling the system cache keeps replies there (world-readable) so every process can read them.
    if (systemCacheState == 2 && !cacheRoot.empty())
        add(sandboxShaderCacheTrimSlash(cacheRoot) + "/native-metal-shaders", false, true);

    // Unsandboxed processes share one per-user cache; sandboxed processes have sharedDir empty.
    if (!sharedDir.empty())
        add(sandboxShaderCacheTrimSlash(sharedDir) + "/native-metal-shaders", false, false);

    // Chromium/WebKit restricted GPU profiles permit Apple-shaped Metal library names under the per-owner cache.
    const bool validUserCache = !darwinUserCache.empty() && darwinUserCache[0] == '/';
    const std::string userCache = validUserCache ? sandboxShaderCacheTrimSlash(darwinUserCache) : std::string();
    if (validUserCache && sandboxShaderCacheValidOwner(owner))
        add(userCache + "/" + owner + "/com.apple.metal/" + owner, true, false);

    if (!cacheRoot.empty())
        add(sandboxShaderCacheTrimSlash(cacheRoot) + "/native-metal-shaders", false, false);

    if (validUserCache)
        add(userCache + "/native-metal-shaders", false, false);

    if (!legacyCachesDir.empty() && legacyCachesDir[0] == '/')
        add(sandboxShaderCacheTrimSlash(legacyCachesDir) + "/native-metal-shaders", false, false);

    return dirs;
}

// Re-encode all 256 bits of the 64-hex-char SHA-256 key as decimal for sandbox-permitted Metal names.
inline std::string sandboxShaderCacheFilename(const std::string &replyName, bool useMetalName) {
    if (!useMetalName)
        return replyName;
    if (replyName.size() < 64)
        return {};
    uint8_t digits[78] = {};   // Least significant first; 2^256 - 1 has 78 decimal digits.
    size_t length = 1;
    for (size_t i = 0; i < 64; i++) {
        const char c = replyName[i];
        unsigned carry = 0;
        if (c >= '0' && c <= '9') carry = (unsigned)(c - '0');
        else if (c >= 'a' && c <= 'f') carry = (unsigned)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') carry = (unsigned)(c - 'A' + 10);
        else return {};
        for (size_t j = 0; j < length; j++) {
            const unsigned value = 16u * digits[j] + carry;
            digits[j] = (uint8_t)(value % 10u);
            carry = value / 10u;
        }
        while (carry) {
            if (length >= sizeof digits)
                return {};
            digits[length++] = (uint8_t)(carry % 10u);
            carry /= 10u;
        }
    }
    std::string decimal(length, '0');
    for (size_t i = 0; i < length; i++)
        decimal[i] = (char)('0' + digits[length - i - 1]);
    return "libraries" + decimal + ".data";
}

inline int sandboxShaderCacheOpenMetalTemporary(const char *path) {
    // All writers of this key share one permitted temporary name. Hold flock through rename.
    int fd = open(path, O_WRONLY | O_CREAT | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0600);
    if (fd < 0)
        return -1;
    struct stat opened = {}, named = {};
    // A competing writer may have renamed this inode after we opened it.
    if (flock(fd, LOCK_EX | LOCK_NB) == 0 && fstat(fd, &opened) == 0 &&
        S_ISREG(opened.st_mode) && opened.st_nlink == 1 &&
        lstat(path, &named) == 0 && opened.st_dev == named.st_dev &&
        opened.st_ino == named.st_ino && ftruncate(fd, 0) == 0)
        return fd;
    close(fd);
    return -1;
}

inline bool sandboxShaderCacheWriteAtomic(const std::string &destination,
                                          bool useMetalName,
                                          bool worldReadable,
                                          const void *bytes,
                                          size_t length) {
    if (destination.empty() || !bytes || !length)
        return false;
    std::string temporary = destination + (useMetalName ? ".tmp" : ".XXXXXX");
    if (temporary.size() >= PATH_MAX)
        return false;
    const int fd = useMetalName
        ? sandboxShaderCacheOpenMetalTemporary(temporary.c_str())
        : mkstemp(temporary.data());
    if (fd < 0)
        return false;
    FILE *stream = fdopen(fd, "wb");
    bool ready = stream && fwrite(bytes, 1, length, stream) == length && fflush(stream) == 0;
    if (ready && worldReadable)
        ready = fchmod(fd, 0644) == 0;
    const bool saved = ready && rename(temporary.c_str(), destination.c_str()) == 0;
    if (!saved)
        unlink(temporary.c_str());
    if (stream)
        fclose(stream);
    else
        close(fd);
    return saved;
}
