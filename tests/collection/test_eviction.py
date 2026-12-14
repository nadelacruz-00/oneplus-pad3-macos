# SPDX-License-Identifier: BSD-2-Clause-Patent
from pathlib import Path
import runpy
import unittest

collection = runpy.run_path(str(Path(__file__).resolve().parents[2] / 'tools/build-support/collection.py'))

ADRP_X0_NEXT_PAGE = 0xb0000000    # adrp x0, #0x1000
ADRP_X0_PREVIOUS_PAGE = 0xf0ffffe0  # adrp x0, #-0x1000
BL_PLUS_8 = 0x94000002


def adrp(pc, page):
    offset = (page - (pc & ~0xfff)) >> 12
    return 0x90000000 | (offset & 3) << 29 | (offset >> 2 & 0x7ffff) << 5


def uleb(values):
    out = bytearray()
    for value in values:
        while value >> 7:
            out.append(value & 0x7f | 0x80)
            value >>= 7
        out.append(value)
    return bytes(out)


class Operands(unittest.TestCase):
    def test_kinds(self):
        pc = 0x10010
        for word, target in ((BL_PLUS_8, pc + 8), (0x17fffffe, pc - 8), (0x54000040, pc + 8), (0xb4000040, pc + 8),
                             (0x36000040, pc + 8), (0x10000040, pc + 8), (0x58000040, pc + 8)):
            with self.subTest(word=hex(word)):
                self.assertEqual(collection['pc_relative'](word, pc), (target, False))
        self.assertEqual(collection['pc_relative'](ADRP_X0_NEXT_PAGE, 0x1234), (0x2000, True))
        self.assertEqual(collection['pc_relative'](ADRP_X0_PREVIOUS_PAGE, 0x2000), (0x1000, True))
        self.assertIsNone(collection['pc_relative'](0x91000000, 0x1000))  # add x0, x0, #0


class MoveCode(unittest.TestCase):
    old, new = 0x4a10f00, 0x41e0f00
    data = (0xdb0000, 0xdb5000)

    def code(self, *words):
        return collection['move_code'](list(words), self.old, self.new, [self.data])

    def test_adrp_to_own_data_follows(self):
        words = [adrp(self.old, 0xdb4000), 0x91000000, adrp(self.old + 8, self.old), 0x17ffffff]  # ..., b -4
        moved = self.code(*words)
        self.assertEqual(collection['pc_relative'](moved[0], self.new), (0xdb4000, True))
        self.assertEqual(moved[0] & 0x9f00001f, 0x90000000)
        self.assertEqual(collection['pc_relative'](moved[2], self.new + 8), (self.new & ~0xfff, True))
        self.assertEqual(moved[1:], words[1:])

    def test_refuses_other_references(self):
        for word in (0x97ffffff, adrp(self.old, 0xdc0000), 0x58ffffe0):  # bl -4, adrp elsewhere, ldr x0, -4
            with self.subTest(word=hex(word)), self.assertRaises(ValueError):
                self.code(word)


class Places(unittest.TestCase):
    def test_smallest_gap_at_the_same_page_offset(self):
        taken = [(0x1000, 0x9000), (0x13000, 0x20000), (0x28000, 0x30000)]
        places = collection['choose_places']({'a': (0x50f00, 0x3000), 'b': (0x60100, 0x100)}, (0x0, 0x30000), taken)
        self.assertEqual(places, {'a': 0xcf00, 'b': 0xc100})
        for name, size in (('a', 0x3000), ('b', 0x100)):
            self.assertEqual(places[name] % 0x4000, {'a': 0xf00, 'b': 0x100}[name])
            self.assertFalse(any(low < places[name] + size and places[name] < high for low, high in taken))

    def test_no_room(self):
        with self.assertRaises(ValueError):
            collection['choose_places']({'a': (0x100, 0x9000)}, (0x0, 0x10000), [(0x4000, 0x8000)])


class FunctionStarts(unittest.TestCase):
    def test_first_offset_moves(self):
        blob = uleb([0x3c29ee0, 0x40, 0x1c]) + bytes(3)
        self.assertEqual(collection['shift_function_starts'](blob, -0x828000), uleb([0x3401ee0, 0x40, 0x1c]) + bytes(3))

    def test_no_room(self):
        with self.assertRaises(ValueError):
            collection['shift_function_starts'](uleb([0x7f]) + bytes(1), 1)


if __name__ == '__main__':
    unittest.main()
