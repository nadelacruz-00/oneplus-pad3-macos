// SPDX-License-Identifier: BSD-2-Clause-Patent
// Pure-POSIX shader cache candidate layout and m2v/v1 depth writability probe.
// Matches metal2vulkan-runtime's directory layout (<root>/v1/<build>/<2>/<hash>)
// so sandbox profiles that deny deep writes fail the probe and fall through.
#pragma once

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static inline bool metalCacheFormatDir(char *dst, size_t dstSize, const char *base, const char *suffix)
{
    if (!base || !base[0])
        return false;
    const size_t len = strlen(base);
    const char *sep = (base[len - 1] == '/') ? "" : "/";
    const int written = snprintf(dst, dstSize, "%s%s%s", base, sep, suffix);
    return written > 0 && static_cast<size_t>(written) < dstSize;
}

static inline void buildMetalCacheCandidates(const char *userCacheDir, const char *userTempDir,
                                             const char *bundleId, const char *progName,
                                             char candidates[5][512])
{
    memset(candidates, 0, sizeof(char) * 5 * 512);
    const char *owner = (bundleId && bundleId[0]) ? bundleId
                        : (progName && progName[0]) ? progName : nullptr;
    if (userCacheDir && userCacheDir[0]) {
        if (owner) {
            char appleMetal[512] = {};
            if (metalCacheFormatDir(appleMetal, sizeof(appleMetal), userCacheDir, "com.apple.metal/")) {
                mkdir(appleMetal, 0700);
                char ownerDir[512] = {};
                const int n = snprintf(ownerDir, sizeof(ownerDir), "%s%s/", appleMetal, owner);
                if (n > 0 && static_cast<size_t>(n) < sizeof(ownerDir)) {
                    mkdir(ownerDir, 0700);
                    memcpy(candidates[0], ownerDir, static_cast<size_t>(n) + 1);
                }
            }
        }
        metalCacheFormatDir(candidates[1], sizeof(candidates[1]), userCacheDir, "");
        if (bundleId && bundleId[0]) {
            char bundleDir[512] = {};
            if (metalCacheFormatDir(bundleDir, sizeof(bundleDir), userCacheDir, bundleId)) {
                if (metalCacheFormatDir(candidates[2], sizeof(candidates[2]), bundleDir, ""))
                    mkdir(candidates[2], 0700);
            }
        }
    }
    if (userTempDir && userTempDir[0])
        metalCacheFormatDir(candidates[3], sizeof(candidates[3]), userTempDir, "");
    snprintf(candidates[4], sizeof(candidates[4]), "/private/var/tmp/");
}

static inline bool probeMetalCacheDir(const char *baseDir, char *outPath, size_t outSize)
{
    if (!metalCacheFormatDir(outPath, outSize, baseDir, "m2v"))
        return false;
    char v1[576] = {};
    const int v1n = snprintf(v1, sizeof(v1), "%s/v1", outPath);
    if (v1n <= 0 || static_cast<size_t>(v1n) >= sizeof(v1))
        return false;
    const bool m2vMade = (mkdir(outPath, 0700) == 0);
    const bool v1Made = (mkdir(v1, 0700) == 0);
    char probe[640] = {};
    const int pn = snprintf(probe, sizeof(probe), "%s/.probe-%ld", v1, static_cast<long>(getpid()));
    if (pn <= 0 || static_cast<size_t>(pn) >= sizeof(probe)) {
        if (v1Made)
            rmdir(v1);
        if (m2vMade)
            rmdir(outPath);
        return false;
    }
    const int fd = open(probe, O_CREAT | O_EXCL | O_WRONLY, 0600);
    if (fd < 0) {
        if (v1Made)
            rmdir(v1);
        if (m2vMade)
            rmdir(outPath);
        return false;
    }
    close(fd);
    unlink(probe);
    return true;
}
