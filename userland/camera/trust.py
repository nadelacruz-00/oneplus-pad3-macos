#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Append signed camera clients to an existing version-2 TrustCache bundle."""
import hashlib
from pathlib import Path
import struct
import sys
import uuid


def cdhash(binary):
    data = Path(binary).read_bytes()
    if data[:4] == b'\xca\xfe\xba\xbe':
        # A universal binary: the arm64 slice, the one these devices run.
        for i in range(struct.unpack_from('>I', data, 4)[0]):
            cputype, _, offset, size = struct.unpack_from('>iiII', data, 8 + 20 * i)
            if cputype == 0x0100000c:
                data = data[offset:offset + size]
                break
        else:
            raise ValueError('No arm64 slice')
    if data[:4] != b'\xcf\xfa\xed\xfe':
        raise ValueError('Expected a 64-bit Mach-O')
    offset = 32
    for _ in range(struct.unpack_from('<I', data, 16)[0]):
        command, size = struct.unpack_from('<II', data, offset)
        if command == 0x1d:
            start, length = struct.unpack_from('<II', data, offset + 8)
            signature = data[start:start+length]
            magic, _, count = struct.unpack_from('>III', signature)
            if magic != 0xfade0cc0:
                raise ValueError('Missing embedded signature')
            for i in range(count):
                _, position = struct.unpack_from('>II', signature, 12 + i*8)
                kind, size = struct.unpack_from('>II', signature, position)
                if kind == 0xfade0c02 and signature[position+37] == 2:
                    return hashlib.sha256(signature[position:position+size]).digest()[:20]
            raise ValueError('Missing SHA-256 CodeDirectory')
        offset += size
    raise ValueError('Unsigned executable')


def merge(original, install):
    root = Path(install)
    hashes = sorted({cdhash(root / name) for name in (
        'usr/local/bin/erhai-camera', 'Applications/ErhaiCamera.app/Contents/MacOS/ErhaiCamera')})
    identifier = uuid.uuid5(uuid.NAMESPACE_URL, 'org.unixnu.ErhaiCamera:' + ''.join(h.hex() for h in hashes))
    module = struct.pack('<I16sI', 2, identifier.bytes, len(hashes))
    module += b''.join(h + bytes([2, 0, 0, 0]) for h in hashes)
    count, = struct.unpack_from('<I', original)
    offsets = list(struct.unpack_from(f'<{count}I', original, 4)) + [len(original)]
    modules = [original[a:b] for a, b in zip(offsets, offsets[1:])] + [module]
    cursor = 4 + 4*len(modules)
    header = struct.pack('<I', len(modules))
    for part in modules:
        header += struct.pack('<I', cursor)
        cursor += len(part)
    return header + b''.join(modules)


if __name__ == '__main__':
    Path(sys.argv[3]).write_bytes(merge(Path(sys.argv[1]).read_bytes(), sys.argv[2]))
