#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""LAB (lab/opd2415): install --keep-android-linux over the OPD2415 lab tablet's real table.

The table is the one tools/install update read from the lab tablet on 2026-12-10 (0.7.3, layout linux-macos,
earlier two-partition macOS): #15-21 by first and last LBA; #1-14 are the board's protected table. Keeping Android
and Linux must leave #1-19 exactly as they are and replace only macos_root and macos_data (#20, #21) with one macos
partition over both, from the same first LBA to the end of the disk."""
import sys
import unittest
from dataclasses import replace
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/installer'))
from layout import (ANDROID, APFS, CFG, EFI, GIB, LINUX, MACOS_NAME, NVRAM, Partition, Table,  # noqa: E402
                    earlier_macos, keep_partitions, plan, validate)

LAB_TAIL = [
    (15, 3228634, 7422937, 'userdata', ANDROID),
    (16, 7424000, 23152639, 'linux_rootfs', LINUX),
    (17, 23152640, 65810431, 'linux_data', LINUX),
    (18, 65810432, 66072575, 'macos_esp', EFI),
    (19, 66072576, 66074623, 'macos_nvram', NVRAM),
    (20, 66074624, 78657535, 'macos_root', APFS),
    (21, 78657536, 124196858, 'macos_data', APFS),
]


def lab_table():
    parts = [Partition(p['number'], p['first'], p['last'], p['name'], p['type'], f'{p["number"]:08X}-0000-4000-8000-0000000000AA',
                       f'{p["number"]:016X}') for p in CFG['protected']]
    parts += [Partition(n, first, last, name, kind, f'{n:08X}-0000-4000-8000-0000000000AA', f'{n:016X}')
              for n, first, last, name, kind in LAB_TAIL]
    return Table(CFG['disk_sectors'], CFG['last_usable_lba'], '0CD87600-0000-4000-8000-0000000000AA', parts)


class Opd2415Keep(unittest.TestCase):
    def test_board_geometry_is_the_opd2415(self):
        self.assertEqual((CFG['disk_sectors'], CFG['last_usable_lba'], CFG['userdata_first_lba']),
                         (124196864, 124196858, 3228634))
        self.assertIn('24976', CFG['project_ids'])

    def test_the_lab_table_is_the_earlier_linux_macos_layout(self):
        table = lab_table()
        self.assertEqual(validate(table), 'linux-macos')
        self.assertTrue(earlier_macos(table))

    def test_keeping_android_and_linux_replaces_only_macos_root_and_data(self):
        table = lab_table()
        new = keep_partitions(table, plan(table, 'linux-macos', 0))
        self.assertEqual(new.parts[:19], table.parts[:19])  # unique GUIDs and attributes included
        macos = new.parts[19]
        self.assertEqual((macos.number, macos.first, macos.last, macos.name, macos.kind),
                         (20, 66074624, 124196858, MACOS_NAME, APFS))
        self.assertEqual(len(new.parts), 20)
        self.assertGreaterEqual(macos.size, CFG['macos_gib'] * GIB)
        self.assertEqual(validate(replace(new, parts=new.parts[:19] + [replace(macos, guid='X')])), 'linux-macos')

    def test_a_moved_linux_partition_is_refused(self):
        table = lab_table()
        moved = replace(table, parts=[replace(p, last=p.last - 2048) if p.name == 'linux_rootfs' else
                                      replace(p, first=p.first - 2048) if p.name == 'linux_data' else p
                                      for p in table.parts])
        with self.assertRaises(ValueError):
            keep_partitions(moved, plan(moved, 'linux-macos', 0))


if __name__ == '__main__':
    unittest.main()
