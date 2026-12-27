#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Write ErhaiCameraShading.h from the lens shading tables of the stock camera tuning.

  shading-tables.py com.qti.tuned.erhaimain.bin com.qti.tuned.erhaifront.bin ErhaiCameraShading.h

The two files are members of odm.img, /lib64/camera/ (pins/stock-license-status.lock.toml).
"""
import hashlib
from pathlib import Path
import struct
import sys

LENS, DRC, EXPOSURE_RATIO, LED, LUX, CCT = 8, 2, 5, 100, 0, 6
D50, A = 5000, 2856


class Tuning:
    """A Qualcomm Parameter Parser V5.6.1 container: a directory of modules, and arrays referenced by count and symbol."""

    def __init__(self, path):
        self.name, self.data = path.name, path.read_bytes()
        self.sha256 = hashlib.sha256(self.data).hexdigest()
        count, = self.words(0xa4, 1)
        sections = {kind: (at, size) for kind, at, size in
                    (self.words(0xa8 + 12 * i, 3) for i in range(count))}
        self.modules, self.symbols, self.base = sections[0], sections[3], sections[1][0]

    def words(self, at, count, kind='I'):
        return struct.unpack_from(f'<{count}{kind}', self.data, at)

    def module(self, name):
        at, size = self.modules
        for entry in range(at, at + size, 60):
            if self.data[entry + 4:entry + 36].rstrip(b'\0') == name:
                return self.base + self.words(entry + 48, 1)[0]
        raise ValueError(f'{self.name}: no {name.decode()}')

    def array(self, at, stride):
        count, symbol = self.words(at, 2)
        index, offset, size, _ = self.words(self.symbols[0] + 16 * (symbol - 1), 4)
        if index != symbol or size != count * stride:
            raise ValueError(f'{self.name}: symbol {symbol} is not {count} records of {stride} bytes')
        return [self.base + offset + stride * i for i in range(count)]

    def leaves(self, records, controls, path=()):
        for at in records:
            here = path + (self.words(at, 2, 'f'),)
            if len(here) < len(controls):
                yield from self.leaves(self.array(at + 8, 24), controls, here)
            else:
                yield dict(zip(controls, here)), self.array(at + 16, 4648)[0]

    def shading(self):
        """{lux index range: [(CCT range, offset, gains of R, Gr, Gb, B)]} without the tables for the LED."""
        at = self.module(b'lsc502_tfe_v2')
        controls = [self.words(c, 1)[0] for c in self.array(at + 32, 4)]
        if controls != [LENS, DRC, EXPOSURE_RATIO, LED, LUX, CCT]:
            raise ValueError(f'{self.name}: triggers {controls}')
        ranges = {}
        for trigger, offset in self.leaves(self.array(at + 388, 24), controls):
            if trigger[LED] == (0, 0):
                gains = self.words(offset, 884, 'f')
                ranges.setdefault(trigger[LUX], []).append(
                    (trigger[CCT], offset, [g / min(gains) for g in gains]))
        return ranges


def pick(tables, cct):
    return min(tables, key=lambda t: max(t[0][0] - cct, cct - t[0][1], 0))


def strengths(ranges, illuminants):
    """Knots (lux index, k) such that 1 + k (g - 1) is the least-squares fit of each range to the brightest one."""
    knots = []
    full = min(ranges)
    for lux in sorted(ranges):
        pairs = [(a - 1, b - 1) for cct in illuminants
                 for a, b in zip(pick(ranges[full], cct)[2], pick(ranges[lux], cct)[2])]
        k = sum(a * b for a, b in pairs) / sum(a * a for a, _ in pairs)
        knots += [(lux[0], k), (lux[1], k)]
    return knots[1:-1]


def render(name, source, table):
    cct, offset, gains = table
    out = [f'// {source.name} at {offset:#x}, {cct[0]:g} to {cct[1]:g} K.',
           f'static const float {name}[4][13][17] = {{']
    for channel in range(4):
        out.append('  {')
        for row in range(13):
            at = 221 * channel + 17 * row
            out.append('    {' + ', '.join(f'{g:.3f}f' for g in gains[at:at + 17]) + '},')
        out.append('  },')
    return out + ['};', '']


def main():
    rear, front = Tuning(Path(sys.argv[1])), Tuning(Path(sys.argv[2]))
    out = ['// SPDX-License-Identifier: LicenseRef-OnePlus-C34-Stock',
           '// Written by shading-tables.py from the lsc502_tfe_v2 module of the stock camera tuning in odm.img /lib64/camera/ of',
           '// OPD2413_11.C.34_1340_202607031844:']
    out += [f'//   {t.name}, SHA-256 {t.sha256}' for t in (rear, front)]
    out += ['// Each table has the gains of the sites R, Gr, Gb and B over the whole field, 17 columns by 13 rows in readout order,',
            '// scaled so that the smallest is 1.', '#pragma once', '']
    for name, source, illuminants in (('Rear', rear, {'': D50}), ('Front', front, {'': D50, 'Warm': A})):
        ranges = source.shading()
        for suffix, cct in illuminants.items():
            out += render(f'kErhaiShading{name}{suffix}', source, pick(ranges[min(ranges)], cct))
        knots = strengths(ranges, illuminants.values())
        out += [f'// {{lux index, share of (gain - 1) that the stock tables keep}}, {name.lower()}.',
                f'static const float kErhaiShading{name}Lux[{len(knots)}][2] = {{',
                '  ' + ', '.join(f'{{{lux:g}.f, {k:.3f}f}}' for lux, k in knots) + ',', '};', '']
    Path(sys.argv[3]).write_text('\n'.join(out[:-1]) + '\n')


if __name__ == '__main__':
    main()
