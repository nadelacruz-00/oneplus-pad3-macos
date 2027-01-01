# SPDX-License-Identifier: BSD-2-Clause-Patent
from pathlib import Path
import runpy
import unittest

collection = runpy.run_path(str(Path(__file__).resolve().parents[2] / 'tools/build-support/collection.py'))


class TrackpadBinding(unittest.TestCase):
    def setUp(self):
        self.stock = {
            'CFBundleIdentifier': collection['MT_DRIVER'],
            'IOClass': 'AppleMultitouchTrackpadHIDEventDriver',
            'IOProviderClass': 'IOHIDInterface', 'VendorID': 1452, 'ProductIDArray': [613],
            'DeviceUsagePairs': [{'DeviceUsage': 2, 'DeviceUsagePage': 1}],
            'DefaultMultitouchProperties': {
                'ForceSupported': True, 'ActuationSupported': True,
                'HIDPointerReportRate': 0,
                'HIDPointerAccelerationMultiplier': 48545,
                'HIDPointerAccelerationTargetRateUs': 8000,
            },
        }
        self.rules = {collection['MT_RULE']: self.stock}
        self.bundles = [{'CFBundleIdentifier': collection['TOPCASE'], 'IOKitPersonalities': self.rules}]
        collection['cover_personality'](self.bundles)

    def check(self):
        collection['check_trackpad'](self.bundles, {collection['MT_DRIVER']})

    def test_donor_without_transport(self):
        self.check()

    def test_stock_parent(self):
        self.stock['IOParentMatch'] = {'IOProviderClass': 'ErhaiCoverHID'}
        with self.assertRaises(ValueError):
            self.check()

    def test_stock_capabilities(self):
        for key in ('ForceSupported', 'ActuationSupported'):
            with self.subTest(key=key):
                self.stock['DefaultMultitouchProperties'][key] = False
                with self.assertRaises(ValueError):
                    self.check()
                self.stock['DefaultMultitouchProperties'][key] = True

    def test_transport(self):
        for name, rule in self.rules.items():
            with self.subTest(rule=name):
                rule['Transport'] = 'USB'
                self.check()
                rule['Transport'] = 'Bluetooth'
                with self.assertRaises(ValueError):
                    self.check()
                del rule['Transport']

    def test_cover_pointer_rate(self):
        stock_defaults = self.stock['DefaultMultitouchProperties']
        self.assertEqual(stock_defaults['HIDPointerReportRate'], 0)
        self.assertEqual(stock_defaults['HIDPointerAccelerationMultiplier'], 48545)
        self.assertEqual(stock_defaults['HIDPointerAccelerationTargetRateUs'], 8000)

        cover_defaults = self.rules[collection['COVER_RULE']]['DefaultMultitouchProperties']
        self.assertEqual(cover_defaults.get('HIDPointerReportRate'), 120)
        self.assertNotIn('HIDPointerAccelerationMultiplier', cover_defaults)
        self.assertNotIn('HIDPointerAccelerationTargetRateUs', cover_defaults)

        cover_defaults['HIDPointerReportRate'] = 0
        with self.assertRaises(ValueError):
            self.check()
        cover_defaults['HIDPointerReportRate'] = 120

        for key, value in (
            ('HIDPointerAccelerationMultiplier', 48545),
            ('HIDPointerAccelerationTargetRateUs', 8000),
        ):
            with self.subTest(key=key):
                cover_defaults[key] = value
                with self.assertRaises(ValueError):
                    self.check()
                del cover_defaults[key]
