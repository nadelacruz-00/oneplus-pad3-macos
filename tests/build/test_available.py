#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""`@available` in a program for macOS: the build container has the function it calls, and every program is linked with it."""
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

REPO = Path(__file__).resolve().parents[2]
RECIPE = REPO / 'tools/build-support/Dockerfile'
LD64 = b'aarch64-apple-darwin-ld'
# libSystem's side on macOS 27.2.3. A version is xxxx.yy.zz in nibbles: build_version_command in mach-o/loader.h, whose PLATFORM_MACOS is 1.
CALLER = '''
#include <assert.h>
bool _availability_version_check(uint32_t count, const struct build_version *versions)
{
    assert(count == 1);
    return versions->platform == 1 && versions->version <= 0x001b0203;
}
int main(void)
{
    assert(__isPlatformVersionAtLeast(1, 27, 2, 3) && __isPlatformVersionAtLeast(1, 27, 1, 4) && __isPlatformVersionAtLeast(1, 26, 3, 4));
    assert(!__isPlatformVersionAtLeast(1, 27, 2, 4) && !__isPlatformVersionAtLeast(1, 27, 3, 0) && !__isPlatformVersionAtLeast(1, 28, 0, 0));
    assert(!__isPlatformVersionAtLeast(2, 27, 0, 0));
}
'''


class Available(unittest.TestCase):
    def test_the_function_asks_libsystem_for_the_version(self):
        source, = re.findall(r"^COPY <<'EOF' /tmp/available\.c\n(.*?)^EOF$", RECIPE.read_text(), re.M | re.S)
        with tempfile.TemporaryDirectory() as directory:
            program = Path(directory) / 'available'
            subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra', '-Werror', '-x', 'c', '-', '-o', program], input=source + CALLER, text=True, check=True)
            subprocess.run([program], check=True)

    def test_every_program_is_linked_with_it(self):
        """ld64 without it links the kernel, its extensions, and what clang hands it, for clang names the library itself."""
        self.assertEqual({str(path.relative_to(REPO)) for directory in ('tools', 'userland') for path in (REPO / directory).rglob('*')
                          if path.is_file() and path.suffix != '.pyc' and LD64 in path.read_bytes()},
                         {'tools/build-support/Dockerfile', 'tools/build-support/kernel.py', 'tools/build-support/krunkit.py'})


if __name__ == '__main__':
    unittest.main()
