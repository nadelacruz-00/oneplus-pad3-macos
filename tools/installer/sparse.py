# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Android sparse RAW/FILL images. FILL zeros replace stale filesystem bytes."""
import hashlib
import os
import struct
from pathlib import Path

BLOCK = 4096
MAGIC = 0xED26FF3A


def logical_size(path):
    with Path(path).open('rb') as stream:
        header = stream.read(28)
    if len(header) == 28 and struct.unpack_from('<I', header)[0] == MAGIC:
        magic, major, minor, fh, ch, block, total, chunks, crc = struct.unpack('<IHHHHIIII', header)
        if major != 1 or fh != 28 or ch != 12 or block != BLOCK:
            raise ValueError('Unsupported sparse image format')
        return block * total
    return Path(path).stat().st_size


def encode(source, destination, first_lba=None):
    """Stream conversion; patch FAT32 hidden-sector fields when installing ESP."""
    size = Path(source).stat().st_size
    if size % BLOCK:
        raise ValueError('Image must have a 4 KiB logical length')
    chunk_size = 4 * 1024 * 1024
    expected_chunks = (size + chunk_size - 1) // chunk_size
    header = struct.pack('<IHHHHIIII', MAGIC, 1, 0, 28, 12, BLOCK, size // BLOCK, expected_chunks, 0)
    zero = bytes(chunk_size)
    with Path(source).open('rb') as src, Path(destination).open('wb') as dst:
        dst.write(header)
        chunks = 0
        while data := src.read(chunk_size):
            offset = src.tell() - len(data)
            if first_lba is not None:
                if offset == 0:
                    if data[82:90] != b'FAT32   ' or struct.unpack_from('<H', data, 11)[0] != BLOCK:
                        raise ValueError('Expected a 4 KiB-sector FAT32 ESP')
                    backup = struct.unpack_from('<H', data, 50)[0] * BLOCK
                patch = bytearray(data)
                for at in (28, backup + 28):
                    if offset <= at < offset + len(patch):
                        struct.pack_into('<I', patch, at - offset, first_lba)
                data = bytes(patch)
            count = len(data) // BLOCK
            # All-zero extents are explicit FILL, never DONT_CARE on reused space.
            if (len(data) == chunk_size and data == zero) or (len(data) != chunk_size and data == bytes(len(data))):
                dst.write(struct.pack('<HHIII', 0xCAC2, 0, count, 16, 0))
            else:
                dst.write(struct.pack('<HHII', 0xCAC1, 0, count, 12 + len(data)))
                dst.write(data)
            chunks += 1
        if chunks != expected_chunks:
            raise ValueError(f'Source length changed while encoding {source}')


def zero_image(path, partition_bytes):
    """Android sparse FILL-zero image spanning an entire partition so reused blocks read back zero."""
    blocks = partition_bytes // BLOCK
    if blocks < 1 or partition_bytes % BLOCK:
        raise ValueError('Partition size is not a whole number of blocks')
    data = struct.pack('<IHHHHIIII', MAGIC, 1, 0, 28, 12, BLOCK, blocks, 1, 0)
    data += struct.pack('<HHIII', 0xCAC2, 0, blocks, 16, 0)
    Path(path).write_bytes(data)


def write(source, device):
    """Write SOURCE, sparse or raw, to DEVICE as fastboot flash would: RAW and FILL chunks written, DONT_CARE left as it
    is. Then read back every written range, past the page cache, and refuse any difference."""
    written = []
    piece = 4 << 20
    with Path(source).open('rb') as src, Path(device).open('r+b') as dst:
        capacity = dst.seek(0, 2)
        need_size = logical_size(source)
        if need_size > capacity:
            raise ValueError(f'{source} ({need_size} bytes) does not fit {device} ({capacity} bytes)')

        def put(offset, data):
            dst.seek(offset)
            dst.write(data)
            written.append((offset, len(data), hashlib.sha256(data).digest()))

        header = src.read(28)
        if len(header) == 28 and struct.unpack_from('<I', header)[0] == MAGIC:
            total_chunks = struct.unpack_from('<I', header, 20)[0]
            offset = 0
            for _ in range(total_chunks):
                kind, _, count, size = struct.unpack('<HHII', src.read(12))
                length = count * BLOCK
                if kind == 0xCAC1:
                    for at in range(0, length, piece):
                        put(offset + at, src.read(min(piece, length - at)))
                elif kind == 0xCAC2:
                    fill = src.read(4) * (piece // 4)
                    for at in range(0, length, piece):
                        put(offset + at, fill[:min(piece, length - at)])
                elif kind == 0xCAC3:
                    pass
                elif kind == 0xCAC4:
                    src.read(4)
                    continue
                else:
                    raise ValueError(f'Unknown sparse chunk type {kind:#x} in {source}')
                offset += length
        else:
            src.seek(0)
            offset = 0
            while data := src.read(piece):
                put(offset, data)
                offset += len(data)
        dst.flush()
        os.fsync(dst.fileno())
        os.posix_fadvise(dst.fileno(), 0, 0, os.POSIX_FADV_DONTNEED)
        for offset, length, want in written:
            dst.seek(offset)
            if hashlib.sha256(dst.read(length)).digest() != want:
                raise ValueError(f'{device} does not read back what was written at byte {offset}')
    return sum(length for _, length, _ in written)
