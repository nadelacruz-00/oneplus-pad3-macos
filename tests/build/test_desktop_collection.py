#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""The macOS build is pinned in several files; a move to another build has to change all of them together."""
import json
from pathlib import Path
import tomllib
import unittest

REPO = Path(__file__).resolve().parents[2]


class DesktopCollectionPins(unittest.TestCase):
    def setUp(self):
        self.pin = tomllib.loads((REPO / 'pins/kernel-build.lock.toml').read_text())['desktop_collection']
        self.apple = tomllib.loads((REPO / 'pins/apple.lock.toml').read_text())

    def test_the_collection_is_a_member_of_the_apple_lock(self):
        self.assertIn(self.pin['build'], self.apple['source'])
        members = [m for m in self.apple['member'] if m['source'] == self.pin['build'] and m['file'] == self.pin['member']]
        self.assertEqual(len(members), 1)

    def test_the_apple_lock_holds_one_build(self):
        self.assertEqual(list(self.apple['source']), [self.pin['build']])
        self.assertEqual({m['source'] for m in self.apple['member']}, {self.pin['build']})

    def test_the_abi_data_was_made_from_the_pinned_collection(self):
        wifi = REPO / f'drivers/soc/wifi/abi/{self.pin["build"]}-mac17j.json'
        xhci = REPO / f'drivers/soc/usb/host/data/usb-xhci/abi-{self.pin["build"]}-mac17j.json'
        for path in (wifi, xhci):
            with self.subTest(path=path.relative_to(REPO)):
                provenance = json.loads(path.read_text())['provenance']
                self.assertEqual(provenance['kernelcache_sha256'], self.pin['sha256'])


if __name__ == '__main__':
    unittest.main()
