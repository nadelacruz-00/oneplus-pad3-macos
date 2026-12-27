// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "ErhaiWifiBoard.h"
#include "WifiFirmware.h"
#include "WifiSha256.h"
#include <IOKit/IOLib.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSDictionary.h>
#include <string.h>

namespace {
struct FirmwareFile {
    const char *name;
    uint32_t size;
    uint8_t digest[32];
};
constexpr FirmwareFile files[] = {ERHAI_WIFI_IMAGES};
// A model's own files (board.toml [[variants.wifi_firmware]]), installed under the name of the one they replace.
constexpr FirmwareFile modelFiles[] = {ERHAI_WIFI_MODEL_IMAGES};

bool pinned(const FirmwareFile &file, const uint8_t digest[32])
{
    if (sm8750wifi::sha256Same(digest, file.digest)) return true;
    for (const auto &own : modelFiles)
        if (!strcmp(own.name, file.name) && sm8750wifi::sha256Same(digest, own.digest)) return true;
    return false;
}
// The worker only sees the validated collection. It retains it across power cycles.
OSDictionary *images;
}

// The service serializes upload, publication and worker creation. The first
// chunk restarts an unfinished upload; the final chunk includes the remaining
// firmware members. The driver never exposes a partial image to the worker.
IOReturn erhai_wifi_accept_firmware(OSData *&upload, OSDictionary *input, uint64_t offset, bool *complete)
{
    *complete = false;
    if (!input) return kIOReturnBadArgument;
    auto *chunk = OSDynamicCast(OSData, input->getObject(files[0].name));
    if (!chunk || !chunk->getLength() || offset > files[0].size ||
        chunk->getLength() > files[0].size - offset) return kIOReturnBadArgument;
    bool last = offset + chunk->getLength() == files[0].size;
    size_t count = sizeof(files) / sizeof(files[0]);
    for (size_t i = 1; last && i < count; ++i) {
        auto *data = OSDynamicCast(OSData, input->getObject(files[i].name));
        if (!data || data->getLength() != files[i].size) {
            IOLog("Sm8750Wifi: firmware member %s requires %u bytes, received %u\n",
                  files[i].name, files[i].size, data ? data->getLength() : 0u);
            return kIOReturnBadArgument;
        }
    }
    if (input->getCount() != (last ? count : 1)) return kIOReturnBadArgument;

    auto *active = __atomic_load_n(&images, __ATOMIC_ACQUIRE);
    if (active) {
        auto *amss = OSDynamicCast(OSData, active->getObject(files[0].name));
        const auto *bytes = static_cast<const uint8_t *>(amss->getBytesNoCopy());
        if (memcmp(bytes + offset, chunk->getBytesNoCopy(), chunk->getLength())) return kIOReturnBadMedia;
        for (size_t i = 1; last && i < count; ++i)
            if (!active->getObject(files[i].name)->isEqualTo(input->getObject(files[i].name)))
                return kIOReturnBadMedia;
        return kIOReturnExclusiveAccess;
    }
    if (!offset) {
        if (upload) upload->release();
        upload = OSData::withCapacity(files[0].size);
    }
    if (!upload) return offset ? kIOReturnNotReady : kIOReturnNoMemory;
    if (offset != upload->getLength()) return kIOReturnBadArgument;

    // Allocate the final dictionary before appending, so a failed allocation
    // leaves this final offset retryable.
    OSDictionary *assembled = last ? OSDictionary::withDictionary(input) : nullptr;
    if (last && !assembled) return kIOReturnNoMemory;
    if (!upload->appendBytes(chunk)) {
        if (assembled) assembled->release();
        return kIOReturnNoMemory;
    }
    if (!last) return kIOReturnSuccess;
    bool installed = assembled->setObject(files[0].name, upload);
    upload->release();
    upload = nullptr;
    if (!installed) { assembled->release(); return kIOReturnNoMemory; }
    for (const auto &f : files) {
        auto *data = OSDynamicCast(OSData, assembled->getObject(f.name));
        sm8750wifi::Sha256 hash{};
        uint8_t result[32];
        sm8750wifi::sha256Update(hash, data->getBytesNoCopy(), f.size);
        sm8750wifi::sha256Final(hash, result);
        if (!pinned(f, result)) {
            IOLog("Sm8750Wifi: firmware member %s is not one this driver pins\n", f.name);
            assembled->release();
            return kIOReturnBadMedia;
        }
    }
    __atomic_store_n(&images, assembled, __ATOMIC_RELEASE);
    *complete = true;
    return kIOReturnSuccess;
}

// Only called when creation of the hardware worker failed.
void erhai_wifi_release_firmware()
{
    OSDictionary *input = __atomic_exchange_n(&images, nullptr, __ATOMIC_ACQ_REL);
    if (input) input->release();
}

int sm8750_wifi_firmware_open(const char **partition)
{
    if (!__atomic_load_n(&images, __ATOMIC_ACQUIRE)) return Sm8750WifiFwNotReady;
    if (partition) *partition = "System";
    return Sm8750WifiFwOk;
}

static const OSData *fileData(const char *name)
{
    auto *input = __atomic_load_n(&images, __ATOMIC_ACQUIRE);
    return input && name ? OSDynamicCast(OSData, input->getObject(name)) : nullptr;
}

int sm8750_wifi_firmware_stat(const char *name, uint32_t *size, const char **directory)
{
    const auto *data = fileData(name);
    if (!data) return Sm8750WifiFwNotFound;
    if (size) *size = data->getLength();
    if (directory) *directory = "WCN7860";
    return Sm8750WifiFwOk;
}

int sm8750_wifi_firmware_read(const char *name, uint64_t offset, void *output, size_t length)
{
    const auto *data = fileData(name);
    if (!data) return Sm8750WifiFwNotFound;
    if (offset > data->getLength() || length > data->getLength() - offset || (length && !output))
        return Sm8750WifiFwRange;
    if (length) memcpy(output, static_cast<const uint8_t *>(data->getBytesNoCopy()) + offset, length);
    return Sm8750WifiFwOk;
}

void sm8750_wifi_firmware_close() {}
