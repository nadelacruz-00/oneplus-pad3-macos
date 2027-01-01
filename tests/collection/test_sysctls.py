# SPDX-License-Identifier: BSD-2-Clause-Patent
from pathlib import Path
import runpy
import unittest

collection = runpy.run_path(str(Path(__file__).resolve().parents[2] / 'tools/build-support/collection.py'))


class TestSysctls(unittest.TestCase):
    kept = ['_sysctl__vm_region_footprint', '_sysctl__kern_cseg_wedge_thread', '_panic_object_not_alive']

    def test_kernel_without_them(self):
        collection['check_sysctls'](self.kept)

    def test_each_is_refused(self):
        for name in collection['TEST_SYSCTLS']:
            with self.subTest(name=name), self.assertRaisesRegex(ValueError, name):
                collection['check_sysctls'](self.kept + [f'_sysctl__{name}'])

    def test_stripped_kernel_is_refused(self):
        with self.assertRaises(ValueError):
            collection['check_sysctls'](['_sysctlbyname'])


if __name__ == '__main__':
    unittest.main()
