# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Call the production layout factory and verify its Metal SPI contract."""
from pathlib import Path
import subprocess
import sys

from submit_frontend import between, pinned_frontend


build, out, sdk = map(Path, sys.argv[1:])
frontend = pinned_frontend(build, out)
program = out / 'texture-layout.mm'
program.write_text('''
#import <Metal/Metal.h>
#import <objc/runtime.h>
#include <algorithm>
#include <atomic>
#include <cassert>
#define NBLOG(...) do {} while (false)
''' + between(frontend, 'typedef struct {uint64_t words[2];} DVMLayoutWatermark;', '// The deallocator of the memory') + '''
@interface LayoutFactory : NSObject
- (id)newTextureLayoutWithDescriptor:(MTLTextureDescriptor *)descriptor isHeapOrBufferBacked:(BOOL)backed;
@end
@implementation LayoutFactory
''' + between(frontend, '- (id)newTextureLayoutWithDescriptor:', '- (id<MTLCommandQueue>)newCommandQueueWithMaxCommandBufferCount:') + '''
@end

int main() {
    @autoreleasepool {
''' + between(frontend, 'static const char *const conformances[][2]', '\n objc_registerClassPair(cls);').rstrip().removesuffix('}') + '''
        LayoutFactory *factory = [LayoutFactory new];
        MTLTextureDescriptor *descriptor = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBC1_RGBA
                                                                                              width:4 height:4 mipmapped:NO];
        id layout = [factory newTextureLayoutWithDescriptor:descriptor isHeapOrBufferBacked:NO];
        Protocol *protocol = objc_getProtocol("MTLTextureLayout");
        assert(protocol && [layout conformsToProtocol:protocol]);
        for (BOOL required : {YES, NO}) {
            unsigned count = 0;
            auto *methods = protocol_copyMethodDescriptionList(protocol, required, YES, &count);
            for (unsigned i = 0; i < count; ++i) {
                Method method = class_getInstanceMethod(object_getClass(layout), methods[i].name);
                assert(method && !strcmp(method_getTypeEncoding(method), methods[i].types));
            }
            free(methods);
        }
        assert([layout size] == 8);
        const uint8_t input[] = {10, 11, 12, 13, 14, 15, 16, 17};
        uint8_t memory[sizeof(input)] = {}, output[sizeof(input)] = {};
        MTLRegion region = MTLRegionMake2D(0, 0, 4, 4);
        [layout copyFromLinearBytes:input linearOffset:0 linearBytesPerRow:sizeof(input)
               linearBytesPerImage:sizeof(input) toTextureMemory:memory textureSlice:0 textureLevel:0 textureRegion:region];
        [layout copyFromTextureMemory:memory textureSlice:0 textureLevel:0 textureRegion:region
                 toLinearBytes:output linearOffset:0 linearBytesPerRow:sizeof(output) linearBytesPerImage:sizeof(output)];
        assert(!memcmp(output, input, sizeof(input)));
        descriptor.pixelFormat = MTLPixelFormatRGBA8Unorm;
        assert([factory newTextureLayoutWithDescriptor:descriptor isHeapOrBufferBacked:NO] == nil);
    }
}
''')
exe = out / 'texture-layout'
subprocess.run(['xcrun', 'clang++', '-isysroot', sdk, '-std=c++17', '-fobjc-arc', '-Wall', '-Wextra', '-Werror',
                '-fsanitize=address,undefined', '-fno-sanitize-recover=all', program,
                '-framework', 'Foundation', '-framework', 'Metal', '-o', exe], check=True)
subprocess.run([exe], check=True)
