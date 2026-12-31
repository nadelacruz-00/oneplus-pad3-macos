# SPDX-License-Identifier: BSD-2-Clause-Patent
"""A kext UUID identifies the linked image used to decode a log format offset."""
from pathlib import Path
import runpy
import unittest

collection = runpy.run_path(str(Path(__file__).resolve().parents[2] / 'tools/build-support/collection.py'))
kc = collection['kc_build_module']()


def image_uuid(bundle='test.driver', message=b'Enable', offset=0, version=b'1.0', target=0, code=0):
    base = 0xffffffe007004000
    reserve = kc['NATIVE_HEADER_RESERVE']
    segments = {name: {'va': base + i * kc['PAGE'], 'data': b'', 'sections': []}
                for i, name in enumerate(kc['kc_native'].SEGMENT_ORDER)}
    text = segments['__TEXT']
    text['data'] = bytes(reserve) + (message + bytes(1)) * 2
    text['sections'] = [('__cstring', base + reserve + offset, len(message) + 1, 2)]
    segments['__TEXT_EXEC']['data'] = bytes([code]) + bytes(7)
    data = segments['__DATA']
    data['data'] = bytes(80) + version.ljust(64, b'\0') + bytes(64)
    sites = [(data['va'] + 180, segments['__TEXT_EXEC']['va'] + target, True, 0xe4fe, False, 0)]
    return kc['native_uuid'](bundle, segments, sites, base)


class NativeUUID(unittest.TestCase):
    def test_repeat_link(self):
        self.assertEqual(image_uuid(), image_uuid())
        self.assertEqual(len(image_uuid()), 16)

    def test_distinct_images(self):
        original = image_uuid()
        for change in (dict(bundle='other.driver'), dict(message=b'Charge'), dict(offset=7),
                       dict(version=b'1.1'), dict(target=4), dict(code=1)):
            with self.subTest(**change):
                self.assertNotEqual(original, image_uuid(**change))
