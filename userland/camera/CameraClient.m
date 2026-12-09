// SPDX-License-Identifier: BSD-2-Clause-Patent
#import "CameraClient.h"
#include "CameraPreview.h"
_Static_assert(sizeof(Sm8750CameraLiveFrame)==72 && sizeof(Sm8750CameraFrameInfo)==192, "Camera response ABI");
_Static_assert(sizeof(Sm8750CameraLiveStartArgs)==8 && sizeof(Sm8750CameraLiveReleaseArgs)==16, "Camera request ABI");
@implementation CameraClient {
    io_connect_t _connection;
    mach_vm_address_t _ring;
    mach_vm_size_t _length;
    BOOL _started;
    kern_return_t _lastError;
}
@synthesize lastError = _lastError;
- (BOOL)open {
    io_service_t service = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("Sm8750Camera"));
    if (!service) { _lastError = kIOReturnNotFound; return NO; }
    _lastError = IOServiceOpen(service, mach_task_self(), 0, &_connection);
    IOObjectRelease(service);
    return !_lastError;
}
- (BOOL)status:(Sm8750CameraFrameInfo *)info {
    size_t size = sizeof *info;
    _lastError = IOConnectCallStructMethod(_connection, kSm8750CameraInfo, NULL, 0, info, &size);
    return !_lastError && size == sizeof *info;
}
- (BOOL)start:(unsigned)sensor {
    Sm8750CameraLiveStartArgs args = {kSm8750CameraLiveVersion, sensor};
    _lastError = IOConnectCallStructMethod(_connection, kSm8750CameraLiveStart, &args, sizeof args, NULL, NULL);
    if (_lastError) return NO;
    _started = YES;
    _lastError = IOConnectMapMemory64(_connection, kSm8750CameraMemoryRing, mach_task_self(), &_ring, &_length,
                                    kIOMapAnywhere | kIOMapReadOnly);
    return !_lastError;
}
- (NSBitmapImageRep *)frame {
    Sm8750CameraLiveFrame f = {0}; size_t size = sizeof f;
    _lastError = IOConnectCallStructMethod(_connection, kSm8750CameraLiveWait, NULL, 0, &f, &size);
    if (_lastError) return nil;
    NSBitmapImageRep *image = nil;
    const uint64_t offset = (uint64_t)f.slot * kSm8750CameraSlotBytes;
    if (size == sizeof f && f.version == kSm8750CameraLiveVersion && f.slot < kSm8750CameraSlots &&
        f.width && f.height && !(f.width % 4) && !(f.height % 2) && f.bayer < 4 && f.black < 1023 &&
        f.stride >= (uint64_t)f.width / 4 * 5 && (uint64_t)f.stride * f.height <= f.bytes &&
        f.bytes <= kSm8750CameraSlotBytes && offset <= _length && f.bytes <= _length - offset) {
        unsigned w = f.width / 2, h = f.height / 2;
        size_t pixels = (size_t)w * h;
        float *work = malloc(pixels * 3 * sizeof(float));
        uint8_t *rgb = malloc(pixels * 3), *bgra = malloc(pixels * 4);
        Sm8750IspStats stats = {0};
        if (work && rgb && bgra && !erhaiPreview((const uint8_t *)(uintptr_t)(_ring + offset), f.width, f.height,
              f.stride, f.bayer, f.black, 1, work, rgb, bgra, &stats)) {
            image = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:NULL pixelsWide:w pixelsHigh:h
                  bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO colorSpaceName:NSDeviceRGBColorSpace
                  bitmapFormat:NSBitmapFormatAlphaNonpremultiplied bytesPerRow:w*4 bitsPerPixel:32];
            // AppKit's bitmap is RGBA. The preview conversion remains BGRA for
            // consumers such as Metal textures and display buffers.
            for (size_t i = 0; image && i < pixels; ++i) {
                uint8_t *d = image.bitmapData + i*4;
                d[0]=bgra[i*4+2]; d[1]=bgra[i*4+1]; d[2]=bgra[i*4]; d[3]=255;
            }
        }
        free(work); free(rgb); free(bgra);
        if (!image) _lastError = kIOReturnNoMemory;
    } else _lastError = kIOReturnBadArgument;
    Sm8750CameraLiveReleaseArgs release = {kSm8750CameraLiveVersion, f.slot, f.sequence};
    kern_return_t rc = IOConnectCallStructMethod(_connection, kSm8750CameraLiveRelease, &release, sizeof release, NULL, NULL);
    if (rc) { _lastError = rc; return nil; }
    return image;
}
- (void)close {
    if (_started) {
        Sm8750CameraLiveStatus status = {0}; size_t size = sizeof status;
        IOConnectCallStructMethod(_connection, kSm8750CameraLiveStop, NULL, 0, &status, &size);
        _started = NO;
    }
    if (_ring) { IOConnectUnmapMemory64(_connection, kSm8750CameraMemoryRing, mach_task_self(), _ring); _ring = 0; }
    if (_connection) { IOServiceClose(_connection); _connection = 0; }
}
- (void)dealloc { [self close]; }
@end
