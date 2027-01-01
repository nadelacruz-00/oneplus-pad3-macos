# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Change a disk's partition table so that one of its two copies is whole at any moment, however the power goes.

gpt_write.py DISK SGDISK-OPTION...: sgdisk computes the new table; it would write both copies before it flushes either."""
import fcntl
import os
from pathlib import Path
import stat
import struct
import subprocess
import sys
import tempfile
import zlib

BLKRRPART, BLKSSZGET = 0x125F, 0x1268
SAVED = 512   # sgdisk --backup: the protective MBR, the two headers and the entries, in sectors of this size


def copies(saved):
    """The table's copies in what sgdisk --backup wrote, the one at the end of the disk first: [(sector, bytes)] each, the header last."""
    found = []
    for at in (2, 1):
        header = saved[at * SAVED:(at + 1) * SAVED]
        magic, _, size, crc, _, own, _, _, _, _, first, count, entry, entries_crc = struct.unpack_from('<8sIIIIQQQQ16sQIII', header)
        entries = saved[3 * SAVED:3 * SAVED + count * entry]
        if magic != b'EFI PART' or zlib.crc32(header[:16] + bytes(4) + header[20:size]) != crc or zlib.crc32(entries) != entries_crc:
            raise ValueError('sgdisk saved no whole partition table')
        found.append([(first, entries), (own, header)])
    if not found[0][1][0] > found[1][1][0] == 1:
        raise ValueError('sgdisk saved the two copies at other places')
    # Some tablets come with a copy at the end that names itself as the other one: sgdisk keeps that, and its --verify refuses it.
    for copy, other in zip(found, (found[1][1][0], found[0][1][0])):
        own, header = copy[1]
        size = struct.unpack_from('<I', header, 12)[0]
        header = header[:16] + bytes(4) + header[20:32] + struct.pack('<Q', other) + header[40:]
        copy[1] = own, header[:16] + struct.pack('<I', zlib.crc32(header[:size])) + header[20:]
    return found


def write(path, options):
    with open(path, 'r+b', buffering=0) as disk:
        device = stat.S_ISBLK(os.fstat(disk.fileno()).st_mode)
        sector = struct.unpack('i', fcntl.ioctl(disk, BLKSSZGET, bytes(4)))[0] if device else SAVED

        def reread():
            """Refused while a partition is in use, which would leave the kernel with the old ones: before the first write too."""
            if device:
                fcntl.ioctl(disk, BLKRRPART)
        reread()
        with tempfile.TemporaryDirectory() as folder:
            new = Path(folder) / 'gpt'
            subprocess.run(['sgdisk', *options, '--pretend', f'--backup={new}', path], check=True)
            table = copies(new.read_bytes())
        for copy in table:
            for first, data in copy:
                data = data.ljust(-(-len(data) // sector) * sector, b'\0')
                if os.pwrite(disk.fileno(), data, first * sector) != len(data):
                    raise OSError(f'short write at sector {first}')
                os.fsync(disk.fileno())
        reread()


if __name__ == '__main__':
    write(sys.argv[1], sys.argv[2:])
