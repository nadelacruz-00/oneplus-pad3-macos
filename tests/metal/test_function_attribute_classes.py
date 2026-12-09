# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Exercise the function reflection methods with known bridge attributes."""
from pathlib import Path
import subprocess
import sys

from submit_frontend import between, pinned_frontend


build, out, sdk = map(Path, sys.argv[1:])
frontend = pinned_frontend(build, out)
start = ('@protocol NBAttributeFields' if '@protocol NBAttributeFields' in frontend
         else '@interface NBFunctionAttribute')
methods = ('- (NSArray *)attributesOfClass:' if 'attributesOfClass:' in frontend
           else '- (NSArray *)stageInputAttributes')
program = out / 'attribute-classes.mm'
program.write_text('''
#import <Metal/Metal.h>
#include <cstdlib>

struct NmbFunction { const char *name; };
static int32_t nmb_function_attribute_count(NmbFunction *f) { return f->name ? 1 : 0; }
static size_t nmb_function_attribute_at(NmbFunction *f, uint32_t at, char *name, size_t capacity, uint64_t *facts) {
    if (at != 0) return 0;
    facts[0] = 3;
    facts[1] = MTLDataTypeFloat3;
    facts[2] = 1;
    facts[3] = 0;
    facts[4] = 1;
    strlcpy(name, f->name, capacity);
    return strlen(f->name);
}
@interface NBFunction : NSObject
@property(nonatomic) NmbFunction *handle;
@property(nonatomic) MTLFunctionType functionType;
- (NSArray *)stageInputAttributes;
- (NSArray *)vertexAttributes;
@end
''' + between(frontend, start, 'static void libraryAirBytes') +
    '@implementation NBFunction\n' + between(frontend, methods, '- (void)dealloc') + r'''
@end

static void check(bool pass, const char *message) {
    if (pass) return;
    fprintf(stderr, "%s\n", message);
    std::exit(1);
}

int main() {
    @autoreleasepool {
        NmbFunction fixture{"position"};
        NBFunction *function = [NBFunction new];
        check(function.stageInputAttributes == nil && function.vertexAttributes == nil, "empty function");
        function.handle = &fixture;
        function.functionType = MTLFunctionTypeVertex;
        check(function.stageInputAttributes.count == 1 && function.vertexAttributes.count == 1, "attribute counts");
        MTLAttribute *stage = function.stageInputAttributes.firstObject;
        MTLVertexAttribute *vertex = function.vertexAttributes.firstObject;
        check([stage isKindOfClass:MTLAttribute.class], "stage input class");
        check([vertex isKindOfClass:MTLVertexAttribute.class], "vertex input class");
        check([stage.name isEqualToString:@"position"] && [vertex.name isEqualToString:stage.name], "attribute names");
        check(stage.attributeIndex == 3 && vertex.attributeIndex == stage.attributeIndex, "attribute indices");
        check(stage.attributeType == MTLDataTypeFloat3 && vertex.attributeType == stage.attributeType, "attribute types");
        check(stage.active && !stage.patchData && stage.patchControlPointData, "stage input flags");
        check(vertex.active && !vertex.patchData && vertex.patchControlPointData, "vertex input flags");
        function.functionType = MTLFunctionTypeFragment;
        check(function.stageInputAttributes.count == 1 && function.vertexAttributes == nil, "fragment attributes");
        fixture.name = nullptr;
        check(function.stageInputAttributes == nil, "backend returned no attributes");
    }
}
''')
exe = out / 'attribute-classes'
subprocess.run(['xcrun', 'clang++', '-isysroot', sdk, '-std=c++17', '-fobjc-arc', '-Wall', '-Wextra', '-Werror',
                '-fsanitize=address,undefined', '-fno-sanitize-recover=all', program,
                '-framework', 'Foundation', '-framework', 'Metal', '-o', exe], check=True)
subprocess.run([exe], check=True)
