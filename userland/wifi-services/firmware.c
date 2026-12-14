// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int result = 1;
static int finished;

struct firmware_file { const char *name; size_t size; };
static const struct firmware_file firmware[] = {
#include "WifiFiles.inc"
};

static CFDataRef read_range(const struct firmware_file *file, size_t offset, size_t length)
{
    char path[128];
    snprintf(path, sizeof(path), "/Library/Firmware/WCN7860/%s", file->name);
    FILE *fp = fopen(path, "rb");
    if (!fp) { perror(path); return NULL; }
    CFMutableDataRef data = NULL;
    if (fseek(fp, 0, SEEK_END) == 0 && ftell(fp) == (long)file->size && fseek(fp, (long)offset, SEEK_SET) == 0)
        data = CFDataCreateMutable(NULL, length);
    if (data) {
        CFDataSetLength(data, length);
        if (fread(CFDataGetMutableBytePtr(data), 1, length, fp) != length) {
            CFRelease(data);
            data = NULL;
        }
    }
    fclose(fp);
    return data;
}

static int send_firmware(io_service_t wifi)
{
    const struct firmware_file *amss = NULL;
    size_t count = sizeof(firmware) / sizeof(firmware[0]);
    for (size_t i = 0; i < count; ++i)
        if (!strcmp(firmware[i].name, "amss20.bin")) amss = &firmware[i];
    if (!amss) return 1;

    // IOUserClient's set-properties MIG entry accepts 4 MiB of serialized
    // data. Leave room for dictionary keys and even XML/base64 serialization.
    const size_t chunk = 0x280000;
    for (size_t offset = 0; offset < amss->size; offset += chunk) {
        size_t part = amss->size - offset;
        if (part > chunk) part = chunk;
        int final = offset + part == amss->size;
        CFMutableDictionaryRef files = CFDictionaryCreateMutable(NULL, count, &kCFTypeDictionaryKeyCallBacks,
                                                                 &kCFTypeDictionaryValueCallBacks);
        if (!files) return 1;
        for (size_t i = 0; i < count; ++i) {
            const struct firmware_file *file = &firmware[i];
            if (file != amss && !final) continue;
            CFDataRef data = read_range(file, file == amss ? offset : 0, file == amss ? part : file->size);
            CFStringRef key = CFStringCreateWithCString(NULL, file->name, kCFStringEncodingASCII);
            if (data && key) CFDictionarySetValue(files, key, data);
            if (data) CFRelease(data);
            if (key) CFRelease(key);
        }
        if (CFDictionaryGetCount(files) != (CFIndex)(final ? count : 1)) { CFRelease(files); return 1; }
        int64_t position = (int64_t)offset;
        CFNumberRef number = CFNumberCreate(NULL, kCFNumberSInt64Type, &position);
        if (!number) { CFRelease(files); return 1; }
        const void *keys[] = {CFSTR("WifiFirmware"), CFSTR("WifiFirmwareOffset")};
        const void *values[] = {files, number};
        CFDictionaryRef props = CFDictionaryCreate(NULL, keys, values, 2, &kCFTypeDictionaryKeyCallBacks,
                                                   &kCFTypeDictionaryValueCallBacks);
        kern_return_t kr = props ? IORegistryEntrySetCFProperties(wifi, props) : kIOReturnNoMemory;
        if (props) CFRelease(props);
        CFRelease(number);
        CFRelease(files);
        if (kr == kIOReturnExclusiveAccess) return 0;
        if (kr != KERN_SUCCESS) {
            fprintf(stderr, "WifiFirmware offset %zu: 0x%x\n", offset, kr);
            return 1;
        }
    }
    return 0;
}

static void matched(void *context, io_iterator_t iterator)
{
    (void)context;
    io_service_t wifi;
    while ((wifi = IOIteratorNext(iterator))) {
        if (!finished) { result = send_firmware(wifi); finished = 1; }
        IOObjectRelease(wifi);
    }
    if (finished) CFRunLoopStop(CFRunLoopGetCurrent());
}

int main(void)
{
    IONotificationPortRef port = IONotificationPortCreate(kIOMainPortDefault);
    if (!port) return 1;
    CFRunLoopAddSource(CFRunLoopGetCurrent(), IONotificationPortGetRunLoopSource(port), kCFRunLoopDefaultMode);
    io_iterator_t iterator = 0;
    kern_return_t kr = IOServiceAddMatchingNotification(port, kIOFirstMatchNotification, IOServiceMatching("Sm8750Wifi"),
                                                         matched, NULL, &iterator);
    if (kr == KERN_SUCCESS) {
        matched(NULL, iterator);
        if (!finished) CFRunLoopRun();
        IOObjectRelease(iterator);
    }
    IONotificationPortDestroy(port);
    return result;
}
