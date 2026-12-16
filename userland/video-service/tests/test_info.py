#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""The decoder plug-in's Info.plist, made from the host's decoder list as the image build makes it."""
from pathlib import Path
import re
import runpy
import tempfile
import unittest

SOURCE = Path(__file__).resolve().parents[1]
BUILD = runpy.run_path(str(SOURCE / 'build.py'))


class InfoPlist(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        # Fails when the host's contract no longer builds into the inventory the plug-in is made from.
        with tempfile.TemporaryDirectory() as work:
            cls.inventory = BUILD['host_inventory'](Path(work))
        cls.entries = BUILD['info_plist'](cls.inventory)['CMClassImplementations']

    def test_one_entry_per_host_decoder(self):
        self.assertEqual(len(self.inventory), 4)
        ids = [e['CMClassImplementationID'] for e in self.entries]
        self.assertEqual(ids, ['org.erhai.sm8750video.service.' + c for c in ('avc', 'hevc', 'vp9', 'av1')])
        for entry, host in zip(self.entries, self.inventory):
            self.assertEqual(entry['CMMatchingInfo']['VTCodecType'], host['Entry']['VTCodecType'])
            self.assertEqual(entry['CMMatchingInfo']['VTDecoderCapabilities'], host['Entry']['VTDecoderCapabilities'])

    def test_in_process_clients_keep_the_host_decoder(self):
        for entry, host in zip(self.entries, self.inventory):
            self.assertLess(entry['CMMatchingInfo']['VTRating'], host['Entry']['VTRating'])

    def test_the_decode_service_may_select_it(self):
        # VTDecoderXPCService drops an entry whose VTAllowSandboxedDecode is false; CMDependencies can hide it.
        for entry in self.entries:
            self.assertNotIn('VTAllowSandboxedDecode', entry['CMMatchingInfo'])
            self.assertNotIn('CMDependencies', entry)
            self.assertIs(entry['CMMatchingInfo']['VTIsHardwareAccelerated'], True)

    def test_factory_is_defined(self):
        source = (SOURCE / 'Sm8750VideoService.cpp').read_text()
        body = source[source.index('extern "C" {'):]
        for entry in self.entries:
            self.assertRegex(body, r'\nOSStatus ' + re.escape(entry['CMFactoryFunction']) + r'\(')


if __name__ == '__main__':
    unittest.main()
