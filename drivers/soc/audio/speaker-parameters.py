#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""The stock parameters of the speaker protection, from the stock calibration library (ACDB) of the board, as the parameter blocks the
DSP reads in shared memory (Sm8750AudioReach.h): SpeakerParameters.h. A board without the protection has none."""
import hashlib
from pathlib import Path
import runpy
import struct
import sys
import tomllib

# The parameter that switches each of Awinic's modules on names its instance; ours are Sm8750AudioReach.h's.
MODULES = {0x10013d14: 'AR_IID_SPK_TUNING', 0x10013d11: 'AR_IID_SPK_PROTECTION', 0x10013d13: 'AR_IID_SPK_FEEDBACK'}
CHUNKS = ('POOL', 'CSLU', 'CAKT', 'CDLU', 'CDDE', 'CDDO')


def words(data, at, count):
    return struct.unpack_from(f'<{count}I', data, at)


def library(data):
    """The chunks of a library, by name."""
    chunks, at = {}, 12
    while at < len(data):
        name, size = struct.unpack_from('<4sI', data, at)
        chunks[name.decode()] = data[at + 8:at + 8 + size]
        at += 8 + size
    if at != len(data) or any(name not in chunks for name in CHUNKS):
        raise ValueError('not a calibration library')
    return chunks


def defaults(chunks, subgraph):
    """(instance, parameter, bytes) of the subgraph's calibration that hangs on no key."""
    pool, subgraphs, keys, lookup, names, values = (chunks[name] for name in CHUNKS)
    at = 4
    for _ in range(*words(subgraphs, 0, 1)):
        found, rows = words(subgraphs, at, 2)
        at += 8
        for i in range(rows):
            keyed, table = words(subgraphs, at + 8 * i, 2)
            if found != subgraph or words(keys, keyed, 1)[0]:
                continue
            _, count, of, to, _ = words(lookup, table, 5)
            if count != 1 or words(names, of, 1) != words(values, to, 1):
                raise ValueError(f'subgraph {subgraph:#x} has no single default')
            for k in range(*words(names, of, 1)):
                instance, parameter = words(names, of + 4 + 8 * k, 2)
                offset, = words(values, to + 4 + 4 * k, 1)
                size, = words(pool, offset, 1)
                yield instance, parameter, pool[offset + 4:offset + 4 + size]
        at += 8 * rows


def blocks(data, subgraphs):
    """The modules' blocks: instance, parameter, size and no error, then the bytes, each block aligned to 8."""
    rows = [row for subgraph in subgraphs for row in defaults(library(data), subgraph)]
    ours = {instance: MODULES[parameter] for instance, parameter, _ in rows if parameter in MODULES}
    if sorted(ours.values()) != sorted(MODULES.values()):
        raise ValueError('the library does not have each module once')
    for instance, parameter, body in rows:
        if instance in ours:
            if len(body) % 4:
                raise ValueError(f'parameter {parameter:#x} is not in words')
            yield [ours[instance], hex(parameter), str(len(body)), '0', *map(hex, words(body, 0, len(body) // 4)), *['0'] * (len(body) // 4 % 2)]


def main(output):
    board = runpy.run_path(str(Path(__file__).resolve().parents[3] / 'tools/board.py'))
    protection = board['CONFIG']['audio'].get('protection')
    rows = [['0']]
    if protection:
        name = protection['library']
        pin = next(p for p in tomllib.loads((board['PINS'] / 'vendor-firmware.lock.toml').read_text())['file'] if p['path'] == name)
        data = (board['FIRMWARE'] / name).read_bytes()
        if hashlib.sha256(data).hexdigest() != pin['sha256']:
            raise ValueError('unexpected calibration library digest')
        rows = list(blocks(data, protection['subgraphs']))
    output.write_text('// SPDX-License-Identifier: LicenseRef-OnePlus-C34-Stock\n#pragma once\n#include "Sm8750AudioReach.h"\n'
                      'static const uint32_t erhai_speaker_parameters[] = {\n' + ''.join(f'    {", ".join(row)},\n' for row in rows) + '};\n')


if __name__ == '__main__':
    main(Path(sys.argv[1]))
