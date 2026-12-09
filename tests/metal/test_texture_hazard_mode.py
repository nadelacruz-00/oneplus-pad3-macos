# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Exercise the production NBTexture query with effective runtime options."""
from pathlib import Path
import subprocess
import sys

from submit_frontend import between, pinned_frontend


build, out, sdk = map(Path, sys.argv[1:])
frontend = pinned_frontend(build, out)
texture = between(frontend, '@implementation NBTexture {', '\n@end')
program = out / 'texture-hazard.mm'
program.write_text('''
#import <Metal/Metal.h>
#include <cassert>

struct TextureFacts { uint64_t options; };
@interface NBTexture : NSObject
@property(nonatomic) TextureFacts descriptor;
@end
@implementation NBTexture
''' + between(texture, '- (MTLResourceOptions)resourceOptions', '- (BOOL)isFramebufferOnly') + '''
@end

int main() {
    @autoreleasepool {
        NBTexture *texture = [NBTexture new];
        id<MTLResource> resource = (id<MTLResource>)texture;
        assert([resource respondsToSelector:@selector(hazardTrackingMode)]);
        texture.descriptor = {MTLResourceStorageModePrivate | MTLResourceHazardTrackingModeTracked};
        assert(resource.hazardTrackingMode == MTLHazardTrackingModeTracked);
        assert(resource.storageMode == MTLStorageModePrivate);
        texture.descriptor = {MTLResourceCPUCacheModeWriteCombined | MTLResourceHazardTrackingModeUntracked};
        assert(resource.hazardTrackingMode == MTLHazardTrackingModeUntracked);
        assert(resource.cpuCacheMode == MTLCPUCacheModeWriteCombined);
    }
}
''')
exe = out / 'texture-hazard'
subprocess.run(['xcrun', 'clang++', '-isysroot', sdk, '-std=c++17', '-fobjc-arc', '-Wall', '-Wextra', '-Werror',
                '-fsanitize=address,undefined', '-fno-sanitize-recover=all', program,
                '-framework', 'Foundation', '-framework', 'Metal', '-o', exe], check=True)
subprocess.run([exe], check=True)
