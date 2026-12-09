# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Exercise the production Metal device methods and answer installer on macOS."""
from pathlib import Path
import re
import subprocess
import sys

from submit_frontend import between, pinned_native_sources


build, out, sdk = map(Path, sys.argv[1:])
file = 'NativeBridgeMetalFrontend.mm'
pinned_native_sources(build, out, [file, 'bridge/NativeMetalObjects.h', 'bridge/NativeMetalObjects.rs'])
frontend = (out / file).read_text()
bridge = out / 'bridge'
answers = between((bridge / 'NativeMetalObjects.rs').read_text(), 'const PUBLIC_ANSWERS', '\n];')
selectors = re.findall(r'\("([^"]+)", (\d+)\)', answers)
tested = {'supportsFamily:', 'supportsTextureWriteRoundingMode:', 'supportsTextureSampleCount:'}
rows = [f'{{"{name}", {kind}}},' for name, kind in selectors if name in tested]
assert len(rows) == len(tested)

program = out / 'device-query.mm'
source = [
    '#import <Metal/Metal.h>',
    '#import <objc/runtime.h>',
    '#import <os/log.h>',
    '#include <mutex>',
    '#include <unordered_map>',
    '#include <unistd.h>',
    '#include "NativeMetalObjects.h"',
    '''
#define NBLOG(...) do {} while (false)
static constexpr bool kMacOS = true;
static NmbDevice *gDevice;
static NSString *lastError() { return @"fixture"; }
static void noteProblem(NSString *) {}
static NSString *familyBlockers(id, SEL, NSInteger) { return @""; }
static BOOL (*gFamilyAnswer)(id, SEL, NSInteger);
static BOOL familyForCaller(id self, SEL cmd, NSInteger family) { return gFamilyAnswer(self, cmd, family); }
static const struct { const char *name; uint32_t kind; } answers[] = {
''',
    *rows,
    '''
};
const char *nmb_device_answer_selector(size_t i, uint32_t *kind) {
    if (i >= sizeof(answers) / sizeof(*answers)) return nullptr;
    *kind = answers[i].kind;
    return answers[i].name;
}
bool nmb_device_answer(const NmbDevice *, const char *name, uint64_t arg, uint64_t *value) {
    *value = !strcmp(name, "supportsFamily:") ? arg == MTLGPUFamilyApple3 :
             !strcmp(name, "supportsTextureWriteRoundingMode:") ? arg == (uint64_t)-1 : arg == 4;
    return true;
}
''',
    between(frontend, 'static std::unordered_map<SEL,uint64_t> gAnswers;', '// droidvmFamilyBlockers:'),
    between(frontend, 'static void installAnswers(Class cls) {', '// With metal-flow='),
    '@interface QueryFixture : NSObject\n@end\n@implementation QueryFixture',
    *re.findall(r'^- .*?(?:supportsCounterSampling:|supportsPlacementSparse |newSharedEventWithOptions:).*$', frontend,
                flags=re.MULTILINE),
    '@end',
    Path('tests/metal/test_device_query_abi.mm').read_text(),
]
program.write_text('\n'.join(source))
exe = out / 'device-query'
subprocess.run(['xcrun', 'clang++', '-isysroot', sdk, '-std=c++17', '-fobjc-arc', '-Wall', '-Wextra', '-Werror',
                '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-I', bridge, program,
                '-framework', 'Foundation', '-framework', 'Metal', '-o', exe], check=True)
subprocess.run([exe], check=True)
