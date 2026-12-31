# SPDX-License-Identifier: BSD-2-Clause-Patent
"""The collection starts where its kernel was linked: a page before the kernel's __TEXT."""
from pathlib import Path
import runpy
import struct
import unittest

kc = runpy.run_path(str(Path(__file__).resolve().parents[2] / 'tools/build-support/collection.py'))['kc_build_module']()


def kernel(text):
    segments = b''.join(struct.pack('<II16s4Q4I', 0x19, 72, name, va, 0x4000, 0, 0, 5, 5, 0, 0)
                        for name, va in ((b'__TEXT', text), (b'__TEXT_EXEC', text + 0x4a18000)))
    return struct.pack('<8I', 0xfeedfacf, 0x100000c, 0xc0000002, 2, 2, len(segments), 0, 0) + segments


class CollectionBase(unittest.TestCase):
    def test_follows_the_kernel(self):
        for base in (0xffffffe007004000, 0xfffffff007004000):
            with self.subTest(base=hex(base)):
                self.assertEqual(kc['Macho'](kernel(base + kc['PAGE'])).base, base)


if __name__ == '__main__':
    unittest.main()
