// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int result = 1;
static int finished;

static int send_firmware(io_service_t gpu)
{
    const char *const names[] = {"gen80000_gmu.bin", "gen80000_sqe.fw", "gen80000_aqe.fw", "gen80000_zap.mbn"};
    CFMutableDictionaryRef files = CFDictionaryCreateMutable(NULL, 4, &kCFTypeDictionaryKeyCallBacks,
                                                              &kCFTypeDictionaryValueCallBacks);
    if (!files) return 1;
    for (unsigned i = 0; i < 4; ++i) {
        char path[128];
        snprintf(path, sizeof(path), "/Library/Firmware/Adreno830/%s", names[i]);
        FILE *fp = fopen(path, "rb");
        if (!fp) { perror(path); CFRelease(files); return 1; }
        long size = fseek(fp, 0, SEEK_END) == 0 ? ftell(fp) : -1;
        CFMutableDataRef data = NULL;
        if (size > 0 && size < 1024 * 1024 && fseek(fp, 0, SEEK_SET) == 0)
            data = CFDataCreateMutable(NULL, size);
        if (data) CFDataSetLength(data, size);
        int complete = data && fread(CFDataGetMutableBytePtr(data), 1, size, fp) == (size_t)size;
        fclose(fp);
        if (!complete) { if (data) CFRelease(data); CFRelease(files); return 1; }
        CFStringRef key = CFStringCreateWithCString(NULL, names[i], kCFStringEncodingASCII);
        if (!key) { CFRelease(data); CFRelease(files); return 1; }
        CFDictionarySetValue(files, key, data);
        CFRelease(key); CFRelease(data);
    }
    kern_return_t kr = IORegistryEntrySetCFProperty(gpu, CFSTR("AdrenoFirmware"), files);
    CFRelease(files);
    fprintf(stderr, "AdrenoFirmware: delivery returned 0x%x\n", kr);
    return kr != KERN_SUCCESS && kr != kIOReturnExclusiveAccess;
}

static void matched(void *context, io_iterator_t iterator)
{
    (void)context;
    io_service_t gpu;
    while ((gpu = IOIteratorNext(iterator))) {
        if (!finished) { result = send_firmware(gpu); finished = 1; }
        IOObjectRelease(gpu);
    }
    if (finished) CFRunLoopStop(CFRunLoopGetCurrent());
}

int main(void)
{
    IONotificationPortRef port = IONotificationPortCreate(kIOMainPortDefault);
    if (!port) return 1;
    CFRunLoopAddSource(CFRunLoopGetCurrent(), IONotificationPortGetRunLoopSource(port), kCFRunLoopDefaultMode);
    io_iterator_t iterator = 0;
    kern_return_t kr = IOServiceAddMatchingNotification(port, kIOFirstMatchNotification, IOServiceMatching("Sm8750Gpu"),
                                                         matched, NULL, &iterator);
    if (kr == KERN_SUCCESS) {
        matched(NULL, iterator);
        if (!finished) CFRunLoopRun();
        IOObjectRelease(iterator);
    }
    IONotificationPortDestroy(port);
    if (result == 0) {
        const char *probe = "/opt/erhai/libexec/erhai-metal-probe";
        execl(probe, probe, (char *)NULL);
        perror(probe);
    }
    return result;
}
