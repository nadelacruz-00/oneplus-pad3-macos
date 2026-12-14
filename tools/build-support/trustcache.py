#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Pure-Python Mach-O CDHash and v2 TrustCache bundle builder."""
from pathlib import Path
import runpy
import struct
import uuid

PROJECT = Path(__file__).resolve().parents[2]


def cdhash(path):
    """Return the 20-byte SHA-256 CDHash of a signed Mach-O binary."""
    return runpy.run_path(str(PROJECT / 'userland/camera/trust.py'))['cdhash'](path)


def trust_bundle(hashes, original, namespace='org.erhai.trustcache'):
    """Prepend a v2 TrustCache module for hashes to an existing TrustCache bundle."""
    unique = sorted({bytes(h) for h in hashes})
    if not unique or any(len(h) != 20 for h in unique):
        raise ValueError('Invalid executable CDHash list')
    identifier = uuid.uuid5(uuid.NAMESPACE_URL, f'{namespace}:' + ''.join(h.hex() for h in unique))
    module = struct.pack('<I16sI', 2, identifier.bytes, len(unique))
    module += b''.join(h + bytes([2, 0, 0, 0]) for h in unique)
    count, = struct.unpack_from('<I', original)
    offsets = list(struct.unpack_from(f'<{count}I', original, 4)) + [len(original)]
    existing = [original[a:b] for a, b in zip(offsets, offsets[1:])]
    if module in existing:
        return original
    modules = [module, *existing]
    cursor = 4 + 4 * len(modules)
    header = struct.pack('<I', len(modules))
    for part in modules:
        header += struct.pack('<I', cursor)
        cursor += len(part)
    return header + b''.join(modules)
