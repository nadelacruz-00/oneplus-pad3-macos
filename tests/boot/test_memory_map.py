#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Offline: the board UEFI memory map, as SEC plans it (tests/boot/memory_oracle.py) for the stock ABL grant, keeps
every board carve-out reserved and hands the OS all other granted RAM."""
from pathlib import Path
import re
import runpy
import tomllib
import unittest

REPO = Path(__file__).resolve().parents[2]
MEMORY = runpy.run_path(str(REPO / 'tools/erhai-memory.py'))
ORACLE = runpy.run_path(str(REPO / 'tests/boot/memory_oracle.py'))
# The live device tree stock ABL hands the stock OS: its /memory nodes are the RAM ABL grants.
LIVE = REPO / 'tests/linux_uefi/fixtures/android-live-sanitized.dtb'
ROW = re.compile(r'\s*\{"([^"]+)",\s*(0x[0-9a-fA-F]+)\w*,\s*(0x[0-9a-fA-F]+)\w*,\s*(.+?)\},?\s*$')
# The firmware's own exception vectors and runtime data stay out of the OS's RAM.
FIRMWARE_OWNED = {'CPU_Vectors', 'Info_Blk', 'Log_Buffer'}


def board_table():
    patch = (REPO / 'firmware/erhai/uefi-erhai.patch').read_text()
    body = patch.split('+++ b/Platforms/OnePlus/erhaiPkg/Library/MemoryMapLib/MemoryMapLib.c\n', 1)[1]
    body = body.split('\ndiff --git', 1)[0].splitlines()[1:]
    return ''.join(line[1:] + '\n' for line in body if line.startswith('+'))


def rows(text):
    """The DDR rows, (start, end, name, attributes), in address order."""
    found = []
    for line in text.splitlines():
        match = ROW.fullmatch(line)
        if match and int(match[2], 16) >= 0x80000000:
            start = int(match[2], 16)
            found.append((start, start + int(match[3], 16), match[1], match[4]))
    return sorted(found)


def usable(table):
    """Rows the OS may take once boot services exit."""
    return [(a, b, name) for a, b, name, attrs in table
            if re.search(r'\b(Conv|BsData)\b', attrs) and not attrs.startswith('NoHob')]


class MemoryMapTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.base = rows(board_table())
        cls.layout = MEMORY['physical_layout'](*(MEMORY['extract'](LIVE)[key] for key in ('banks', 'granted', 'reserved')))
        cls.staged = rows(ORACLE['fd_map'](cls.layout, board_table())[0])
        board = tomllib.loads((REPO / 'boards/erhai/board.toml').read_text())
        cls.carve_outs = sorted((base, base + size, name) for name, base, size in board['sensors']['reserved'])
        cls.processors = [(board['adsp']['image_base'], board['adsp']['image_base'] + board['adsp']['image_size']),
                          (board['adsp']['dtb_base'], board['adsp']['dtb_base'] + board['adsp']['dtb_size']),
                          (board['video']['carveout_base'], board['video']['carveout_base'] + board['video']['carveout_size'])]

    def test_rows_do_not_overlap(self):
        # SEC stops in ValidateMemoryMap when two DDR rows overlap.
        for table in (self.base, self.staged):
            for left, right in zip(table, table[1:]):
                self.assertLessEqual(left[1], right[0], f'{left[2]} overlaps {right[2]}')

    def test_pil_reserved_spans_whole_carve_outs(self):
        (start, end), = [(a, b) for a, b, name, _ in self.base if name == 'PIL_Reserved']
        for a, b, name in self.carve_outs:
            self.assertFalse(a < start < b or a < end < b, f'PIL_Reserved cuts through {name}')
        self.assertIn(start, [a for a, _, _ in self.carve_outs])
        self.assertIn(end, [b for _, b, _ in self.carve_outs])
        for a, b in self.processors:
            self.assertTrue(start <= a and b <= end, f'{a:#x}..{b:#x} lies outside PIL_Reserved')

    def test_carve_outs_stay_reserved(self):
        for a, b, name in self.carve_outs + [(a, b, 'processor region') for a, b in self.processors]:
            for x, y, row in usable(self.staged):
                self.assertFalse(x < b and a < y, f'{row} hands the OS part of {name}')

    def test_os_gets_granted_ram(self):
        offered = MEMORY['merge']([[a, b] for a, b, _ in usable(self.staged)])
        self.assertEqual(MEMORY['subtract'](offered, self.layout['granted']), [], 'the OS is offered RAM ABL does not grant')
        expected = MEMORY['subtract'](self.layout['granted'], self.layout['reserved'])
        for a, b in MEMORY['subtract'](expected, offered):
            holders = {name for x, y, name, _ in self.staged if x < b and a < y}
            self.assertTrue(holders and holders <= FIRMWARE_OWNED, f'{a:#x}..{b:#x} withheld by {holders or "no row"}')


    def test_board_dts_holds_stock_no_map_regions(self):
        # The memory map is usually collected in Ubuntu, whose device tree lacks some stock no-map nodes;
        # boards/erhai/erhai.dts alone must still hold every no-map region of the stock live tree.
        live = MEMORY['extract'](LIVE)
        bare = MEMORY['physical_layout'](live['banks'], live['granted'], [])
        for a, b in live['reserved']:
            self.assertEqual(MEMORY['subtract']([[a, b]], bare['reserved']), [], f'{a:#x}..{b:#x} is handed to the OS')

if __name__ == '__main__':
    unittest.main()
