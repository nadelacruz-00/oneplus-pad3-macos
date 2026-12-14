// SPDX-License-Identifier: MIT
#include "AppCompatHelpers.h"

#include <assert.h>
#include <stdint.h>
#include <string.h>
#include <fstream>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <vector>

static void putBe32(std::vector<uint8_t> &buf, size_t off, uint32_t v)
{
    buf[off + 0] = static_cast<uint8_t>((v >> 24) & 0xff);
    buf[off + 1] = static_cast<uint8_t>((v >> 16) & 0xff);
    buf[off + 2] = static_cast<uint8_t>((v >> 8) & 0xff);
    buf[off + 3] = static_cast<uint8_t>(v & 0xff);
}

static void putLe32(std::vector<uint8_t> &buf, size_t off, uint32_t v)
{
    buf[off + 0] = static_cast<uint8_t>(v & 0xff);
    buf[off + 1] = static_cast<uint8_t>((v >> 8) & 0xff);
    buf[off + 2] = static_cast<uint8_t>((v >> 16) & 0xff);
    buf[off + 3] = static_cast<uint8_t>((v >> 24) & 0xff);
}

static void putLe64(std::vector<uint8_t> &buf, size_t off, uint64_t v)
{
    putLe32(buf, off, static_cast<uint32_t>(v & 0xffffffffu));
    putLe32(buf, off + 4, static_cast<uint32_t>(v >> 32));
}

static void testNonFatAndRawAirSlice(void)
{
    const uint8_t mtlb[8] = {'M', 'T', 'L', 'B', 1, 0, 0, 0};
    const uint8_t *out = nullptr;
    size_t outLen = 0;
    assert(nbFindAirSlice(mtlb, sizeof(mtlb), &out, &outLen) == NbFatStatus::NotFat);
    assert(out == mtlb && outLen == sizeof(mtlb));

    // Fat container: slice 0 = GPU ISA (0x01000013), slice 1 = raw AIR (0x01000017).
    const size_t headerSize = 8 + 2 * 20;
    std::vector<uint8_t> fat(headerSize + 12 + 8, 0);
    putBe32(fat, 0, 0xcafebabeu);
    putBe32(fat, 4, 2u);
    putBe32(fat, 8 + 0, 0x01000013u);
    putBe32(fat, 8 + 4, 0x163u);
    putBe32(fat, 8 + 8, static_cast<uint32_t>(headerSize));
    putBe32(fat, 8 + 12, 12u);
    putBe32(fat, 28 + 0, 0x01000017u);
    putBe32(fat, 28 + 8, static_cast<uint32_t>(headerSize + 12));
    putBe32(fat, 28 + 12, 8u);
    memcpy(fat.data() + headerSize + 12, mtlb, 8);

    assert(nbFindAirSlice(fat.data(), fat.size(), &out, &outLen) == NbFatStatus::FoundAir);
    assert(out == fat.data() + headerSize + 12 && outLen == 8);
}

static void testMachOAirSliceUnwrap(void)
{
    // Build a Mach-O 64 slice (32B header + 72B LC_SEGMENT_64 + 80B section_64 + 6B payload).
    const size_t sliceLen = 32 + 72 + 80 + 6;
    const size_t fatOff = 8 + 20;
    std::vector<uint8_t> fat(fatOff + sliceLen, 0);
    putBe32(fat, 0, 0xcafebabeu);
    putBe32(fat, 4, 1u);
    putBe32(fat, 8, 0x01000017u);
    putBe32(fat, 16, static_cast<uint32_t>(fatOff));
    putBe32(fat, 20, static_cast<uint32_t>(sliceLen));

    putLe32(fat, fatOff + 0, 0xfeedfacfu);
    putLe32(fat, fatOff + 16, 1u);   // ncmds
    putLe32(fat, fatOff + 32, 0x19u);   // LC_SEGMENT_64
    putLe32(fat, fatOff + 36, 72u + 80u);   // cmdsize
    putLe32(fat, fatOff + 32 + 64, 1u);   // nsects
    const size_t secOff = fatOff + 32 + 72;
    memcpy(fat.data() + secOff + 0, "__metallib", 10);
    memcpy(fat.data() + secOff + 16, "__TEXT", 6);
    putLe64(fat, secOff + 40, 6u);
    putLe32(fat, secOff + 48, 32u + 72u + 80u);
    memcpy(fat.data() + fatOff + 32 + 72 + 80, "MTLBOX", 6);

    const uint8_t *out = nullptr;
    size_t outLen = 0;
    assert(nbFindAirSlice(fat.data(), fat.size(), &out, &outLen) == NbFatStatus::FoundAir);
    assert(outLen == 6 && memcmp(out, "MTLBOX", 6) == 0);

    // Corrupt section offset beyond slice -> refused cleanly.
    putLe32(fat, secOff + 48, static_cast<uint32_t>(sliceLen));
    assert(nbFindAirSlice(fat.data(), fat.size(), &out, &outLen) == NbFatStatus::NoAirSlice);

    // Rename section so __metallib is missing -> refused cleanly.
    memcpy(fat.data() + secOff + 0, "__other\0\0\0", 10);
    assert(nbFindAirSlice(fat.data(), fat.size(), &out, &outLen) == NbFatStatus::NoAirSlice);
}

static void testFatFailures(void)
{
    const uint8_t *out = nullptr;
    size_t outLen = 0;

    // GPU-ISA-only fat -> NoAirSlice.
    std::vector<uint8_t> gpuOnly(8 + 20 + 4, 0);
    putBe32(gpuOnly, 0, 0xcafebabeu);
    putBe32(gpuOnly, 4, 1u);
    putBe32(gpuOnly, 8, 0x01000013u);
    putBe32(gpuOnly, 16, 28u);
    putBe32(gpuOnly, 20, 4u);
    assert(nbFindAirSlice(gpuOnly.data(), gpuOnly.size(), &out, &outLen) == NbFatStatus::NoAirSlice);

    // Forged slice count exceeding file length -> NoAirSlice.
    putBe32(gpuOnly, 4, 99u);
    assert(nbFindAirSlice(gpuOnly.data(), gpuOnly.size(), &out, &outLen) == NbFatStatus::NoAirSlice);

    // AIR slice pointing past EOF -> NoAirSlice.
    putBe32(gpuOnly, 4, 1u);
    putBe32(gpuOnly, 8, 0x01000017u);
    putBe32(gpuOnly, 16, 28u);
    putBe32(gpuOnly, 20, 4096u);
    assert(nbFindAirSlice(gpuOnly.data(), gpuOnly.size(), &out, &outLen) == NbFatStatus::NoAirSlice);
}

// Every caller gets the bridge's one answer to supportsFamily:: the families it claims without the runtime's audit are the bridge's
// TARGET_FAMILIES, and the frontend installs that answer without a wrapper that looks at the caller.
static std::string readSource(const char *path)
{
    std::ifstream in(path);
    assert(in);
    std::stringstream text;
    text << in.rdbuf();
    return text.str();
}

static void testFamiliesForEveryCaller(void)
{
    const std::string bridge = readSource("userland/metal/NativeMetal/bridge/NativeMetalObjects.rs");
    const size_t start = bridge.find("const TARGET_FAMILIES");
    assert(start != std::string::npos);
    const std::string list = bridge.substr(start, bridge.find("];", start) - start);
    std::set<std::string> claimed;
    const std::regex family("GpuFamily::(\\w+)");
    for (std::sregex_iterator i(list.begin(), list.end(), family), end; i != end; ++i)
        claimed.insert((*i)[1]);
    // The OS's clients gate on these: Core Image (Apple2), QuartzCore (Apple3), ANGLE, Dawn and WebKit's WebGPU (Mac2).
    assert(claimed.count("Apple1") && claimed.count("Apple2") && claimed.count("Apple3"));
    assert(claimed.count("Common1") && claimed.count("Common2"));
    assert(claimed.count("Mac1") && claimed.count("Mac2"));
    // Apple4 and later rest on tile memory and the pixel interlock: the runtime's audit answers them.
    for (const char *audited : {"Apple4", "Apple5", "Apple6", "Apple7", "Apple8", "Apple9", "Apple10", "Metal3", "Metal4", "Common3"})
        assert(!claimed.count(audited));
    assert(claimed.size() == 7);

    const std::string frontend = readSource("userland/metal/NativeMetal/NativeBridgeMetalFrontend.mm");
    assert(frontend.find("method_setImplementation(family") == std::string::npos);
    assert(frontend.find("familyForCaller") == std::string::npos);
    assert(bridge.find("NATIVE_METAL_TILE") == std::string::npos);
    // textureBarrier is the render-target barrier the SDK names as its replacement.
    assert(frontend.find("- (void)textureBarrier {\n [self memoryBarrierWithScope:MTLBarrierScopeRenderTargets") != std::string::npos);
    assert(readSource("userland/metal/patches/series").find("texture-barrier-is-a-render-target-barrier.patch") != std::string::npos);
}

int main(void)
{
    testNonFatAndRawAirSlice();
    testMachOAirSliceUnwrap();
    testFatFailures();
    testFamiliesForEveryCaller();
    return 0;
}
