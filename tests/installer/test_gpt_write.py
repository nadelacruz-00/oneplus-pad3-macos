#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""A partition table written by gpt_write.py over sgdisk's own, with the power going after each of its writes."""
from pathlib import Path
import os
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/installer'))
import gpt_write

GUIDS = ('11111111-2222-3333-4444-555555555555', '66666666-7777-8888-9999-AAAAAAAAAAAA')
OLD = ['--set-alignment=1', '--new=1:2048:4095', '--change-name=1:kept', '--partition-guid=1:' + GUIDS[0],
       '--new=2:4096:40959', '--change-name=2:moved', '--partition-guid=2:' + GUIDS[1]]
NEW = ['--set-alignment=1', '--delete=2', '--new=2:8192:81919', '--change-name=2:moved', '--partition-guid=2:' + GUIDS[1]]


class Cut(Exception):
    pass


class Write(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.disk = Path(folder.name) / 'disk'
        self.disk.touch()
        os.truncate(self.disk, 64 << 20)
        self.sgdisk(*OLD)

    def sgdisk(self, *options):
        return subprocess.run(['sgdisk', *options, self.disk], check=True, capture_output=True, text=True).stdout

    def moved(self):
        """The last sector of the partition that moves, as sgdisk reads the table, from its other copy where one is damaged."""
        return [line.split()[2] for line in self.sgdisk('--print').splitlines() if line.endswith(' moved')]

    def test_the_table_is_the_one_sgdisk_makes(self):
        gpt_write.write(self.disk, NEW)
        written = self.disk.read_bytes()
        self.assertIn('No problems found', self.sgdisk('--verify'))
        self.assertEqual(self.moved(), ['81919'])
        self.sgdisk(*NEW)
        self.assertEqual(self.disk.read_bytes(), written)

    def test_a_copy_that_names_itself_as_the_other_one(self):
        last = os.path.getsize(self.disk) // 512 - 1
        with self.disk.open('r+b') as disk:
            disk.seek(last * 512)
            header = disk.read(92)
            header = header[:16] + bytes(4) + header[20:32] + struct.pack('<Q', last) + header[40:]
            disk.seek(last * 512)
            disk.write(header[:16] + struct.pack('<I', zlib.crc32(header)) + header[20:])
        self.assertNotIn('No problems found', self.sgdisk('--verify'))
        gpt_write.write(self.disk, NEW)
        self.assertIn('No problems found', self.sgdisk('--verify'))
        self.assertEqual(self.moved(), ['81919'])

    def test_one_copy_is_whole_after_each_write(self):
        before, seen = self.disk.read_bytes(), []
        for writes in range(5):
            self.disk.write_bytes(before)
            left, pwrite = [writes], os.pwrite

            def cut(*args):
                if not left[0]:
                    raise Cut
                left[0] -= 1
                return pwrite(*args)
            with mock.patch.object(gpt_write.os, 'pwrite', cut):
                try:
                    gpt_write.write(self.disk, NEW)
                except Cut:
                    pass
            seen += self.moved()
        self.assertEqual(seen, ['40959', '40959', '40959', '81919', '81919'])

    def test_a_table_sgdisk_did_not_save_whole_is_not_written(self):
        before = self.disk.read_bytes()
        with mock.patch.object(gpt_write.zlib, 'crc32', lambda data: 0), self.assertRaisesRegex(ValueError, 'no whole partition table'):
            gpt_write.write(self.disk, NEW)
        self.assertEqual(self.disk.read_bytes(), before)


if __name__ == '__main__':
    unittest.main()
