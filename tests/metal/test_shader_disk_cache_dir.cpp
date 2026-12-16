// SPDX-License-Identifier: BSD-2-Clause-Patent
// shaderDiskCacheDirectory (SharedShaderCache.h): the directory the frontend hands Turnip for its shader disk cache, or none.
#include <cassert>
#include <cstdarg>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

static bool sandboxed, writeAllowed;
extern "C" int sandbox_check(pid_t, const char *operation, int, ...) {
    if (!operation) return sandboxed ? 1 : 0;
    return writeAllowed ? 0 : 1;
}

#include "SharedShaderCache.h"

static bool isDirectory(const std::string &path) {
    struct stat st = {};
    return !stat(path.c_str(), &st) && S_ISDIR(st.st_mode);
}

int main() {
    char base[] = "/tmp/shader-disk-cache-XXXXXX";
    assert(mkdtemp(base));
    const std::string root = base;

    // No cache directory for the device: no disk cache.
    assert(shaderDiskCacheDirectory("").empty());
    // A sandbox that refuses the write: no disk cache, and nothing made.
    sandboxed = true; writeAllowed = false;
    assert(shaderDiskCacheDirectory(root).empty());
    assert(!isDirectory(root + "/ir3"));
    // A sandbox that allows it, and a process outside any sandbox: <root>/ir3, made.
    writeAllowed = true;
    assert(shaderDiskCacheDirectory(root) == root + "/ir3");
    assert(isDirectory(root + "/ir3"));
    sandboxed = false; writeAllowed = false;
    assert(shaderDiskCacheDirectory(root) == root + "/ir3");
    // A root where ir3 cannot be made: no disk cache.
    assert(shaderDiskCacheDirectory(root + "/missing").empty());

    rmdir((root + "/ir3").c_str());
    rmdir(base);
    return 0;
}
