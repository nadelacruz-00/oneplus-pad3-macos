# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Exercise the production SPI object, factory and protocol registration."""
from pathlib import Path
import subprocess
import sys

from submit_frontend import between, pinned_frontend


build, out, sdk = map(Path, sys.argv[1:])
frontend = pinned_frontend(build, out)
program = out / 'resource-group.mm'
program.write_text('''
#import <Metal/Metal.h>
#import <objc/runtime.h>
#include <cassert>

@interface NBObject : NSObject
@end
@implementation NBObject
@end
''' + between(frontend, '@interface NBResourceGroup', '// Creation and archive population') + '''
@interface GroupFactory : NSObject
- (id)newResourceGroupFromResources:(const id __unsafe_unretained [])resources count:(NSUInteger)count;
@end
@implementation GroupFactory
''' + between(frontend, '- (id)newResourceGroupFromResources:', '// Apple\'s texture layout') + '''
@end

int main() {
    @autoreleasepool {
''' + between(frontend, 'static const char *const conformances[][2]', '\n objc_registerClassPair(cls);').rstrip().removesuffix('}') + '''
        Protocol *protocol = objc_getProtocol("MTLResourceGroupSPI");
        SEL contains = sel_registerName("containsResource:");
        const char *encoding = protocol_getMethodDescription(protocol, contains, YES, YES).types;
        assert(protocol && encoding);
        GroupFactory *factory = [GroupFactory new];
        NSObject *resource = [NSObject new];
        NSObject *other = [NSObject new];
        const id __unsafe_unretained members[] = {resource, nil};
        id group = [factory newResourceGroupFromResources:members count:2];
        id empty = [factory newResourceGroupFromResources:nullptr count:0];
        assert([group conformsToProtocol:protocol]);
        Method method = class_getInstanceMethod(object_getClass(group), contains);
        assert(method && !strcmp(encoding, method_getTypeEncoding(method)));
        auto membership = (BOOL (*)(id, SEL, id))method_getImplementation(method);
        assert(membership(group, contains, resource));
        assert(!membership(group, contains, other));
        assert(!membership(empty, contains, resource));
    }
}
''')
exe = out / 'resource-group'
subprocess.run(['xcrun', 'clang++', '-isysroot', sdk, '-std=c++17', '-fobjc-arc', '-Wall', '-Wextra', '-Werror',
                '-fsanitize=address,undefined', '-fno-sanitize-recover=all', program,
                '-framework', 'Foundation', '-framework', 'Metal', '-o', exe], check=True)
subprocess.run([exe], check=True)
