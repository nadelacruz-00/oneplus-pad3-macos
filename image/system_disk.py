# SPDX-License-Identifier: BSD-2-Clause-Patent
"""The system disk: Apple's System volume and the Data volume in one APFS container, a volume group as on a Mac.

The disk is what the native block driver serves from the macOS partition. Like a Mac's internal disk it holds a GUID
partition table (512-byte sectors, the driver's block size) with the iBoot system container (Apple_APFS_ISC: the xART and
Hardware volumes that launchd's mount phase looks for in a container of its own) and the main container. The main container
is Apple's OS image, grown in place to fill its partition, with the Data, Preboot and VM volumes added and the Data volume
in a group with Apple's System volume (image/apfs-tools/scripts/apfs-add-volumes.py): of the System volume only its group
UUID changes, as a restore leaves it.

The macOS partition holds the disk as a self-contained store (drivers/common/ramblock/PersistOverlay.h): block 0 the
header, then a presence bitmap with a bit per page of the disk, then page i at block 1 + bitmap blocks + i. A clear bit reads
as a zero page, so an installation writes the header, the bitmap and the pages that hold data, nothing else. It writes them in
two images, as the driver initialises a store: the first clears the header block and writes the bitmap and the pages, the second
writes only the header. An installation stopped before the second leaves no valid header, and the driver opens no store there.
"""
import hashlib
import importlib.util
import os
from pathlib import Path
import struct
import sys
import tempfile
import uuid
import zlib

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from packed_ramdisk import data_ranges, logical_hash  # noqa: E402

PAGE = 4096
SECTOR = 512
MIB = 1 << 20
ISC_BYTES = 1024 * MIB   # mkapfs allows a volume per 512 MiB: room for xART and Hardware
APFS = uuid.UUID('7c3457ef-0000-11aa-aa11-00306543ecac')
APFS_ISC = uuid.UUID('69646961-6700-11aa-aa11-00306543ecac')
# The disk's own GUIDs are derived from these names, so the same inputs give the same bytes.
NAMESPACE = uuid.UUID('6a1b2c3d-4e5f-4061-8a72-93b4c5d6e7f8')
# Store header extension flags (PersistOverlay.h): every page of the disk is in the store, and the store is the system disk.
SELF_CONTAINED, SYSTEM = 1, 4


def store_pages(partition_bytes):
    """The pages of the largest disk whose store fits a partition of this size, in whole MiB."""
    blocks = partition_bytes // PAGE
    pages = blocks - 1 - -(-blocks // (8 * PAGE + 1))
    while 1 + -(-pages // (8 * PAGE)) + pages > blocks:
        pages -= 1
    return pages // (MIB // PAGE) * (MIB // PAGE)


def geometry(logical):
    """(first byte, bytes) of the iBoot system container and of the main container on a disk of LOGICAL bytes."""
    if logical % MIB or logical < 64 * 1024 * MIB:
        raise ValueError('the system disk must be whole MiB and at least 64 GiB')
    isc = (MIB, ISC_BYTES)
    main = (MIB + ISC_BYTES, logical - MIB - ISC_BYTES - MIB)
    return isc, main


def _gpt_name(name):
    return name.encode('utf-16-le').ljust(72, b'\0')


def gpt(logical):
    """The protective MBR and both GPT copies of the disk: [(byte offset, bytes)]."""
    sectors = logical // SECTOR
    isc, main = geometry(logical)
    entries = bytearray(128 * 128)
    for index, (kind, name, (first, size)) in enumerate([(APFS_ISC, 'iBootSystemContainer', isc), (APFS, 'Container', main)]):
        struct.pack_into('<16s16sQQQ72s', entries, 128 * index, kind.bytes_le, uuid.uuid5(NAMESPACE, name).bytes_le,
                         first // SECTOR, (first + size) // SECTOR - 1, 0, _gpt_name(name))
    entries_crc = zlib.crc32(entries)

    def header(current, backup, table):
        block = bytearray(SECTOR)
        struct.pack_into('<8sIIIIQQQQ16sQIII', block, 0, b'EFI PART', 0x10000, 92, 0, 0, current, backup, 34, sectors - 34,
                         uuid.uuid5(NAMESPACE, 'disk').bytes_le, table, 128, 128, entries_crc)
        struct.pack_into('<I', block, 16, zlib.crc32(block[:92]))
        return bytes(block)

    mbr = bytearray(SECTOR)
    struct.pack_into('<8BII', mbr, 446, 0, 0, 2, 0, 0xee, 0xff, 0xff, 0xff, 1, min(sectors - 1, 0xffffffff))
    mbr[510:512] = b'\x55\xaa'
    return [(0, bytes(mbr)), (SECTOR, header(1, sectors - 1, 2)), (2 * SECTOR, bytes(entries)),
            ((sectors - 33) * SECTOR, bytes(entries)), ((sectors - 1) * SECTOR, header(sectors - 1, 1, sectors - 33))]


def copy_into(source, disk, offset):
    """Copy the data regions of SOURCE into DISK at OFFSET; its holes stay holes."""
    size = Path(source).stat().st_size
    with open(source, 'rb') as src, open(disk, 'r+b') as dst:
        for start, end in data_ranges(src, size):
            done = start
            while done < end:
                done += os.copy_file_range(src.fileno(), dst.fileno(), end - done, done, offset + done)


def volume_tools(mkapfs):
    """macOS-DroidVM's apfs-add-volumes.py, with the pinned mkapfs."""
    spec = importlib.util.spec_from_file_location('apfs_add_volumes', HERE / 'apfs-tools/scripts/apfs-add-volumes.py')
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    module.MKAPFS = Path(mkapfs)
    return module


def isc_container(tools, mkapfs, path, uuids):
    """The iBoot system container: an xART and a Hardware volume. mkapfs makes the first volume; its role is set in place."""
    with open(path, 'xb') as handle:
        handle.truncate(ISC_BYTES)
    tools.subprocess.run(['unshare', '-r', str(mkapfs), '-L', 'xART', '-u', uuids['xART'], str(path)], check=True,
                         stdout=tools.subprocess.DEVNULL)
    image = tools.Image(path)
    (_, _, block, apsb), = tools.Container(image).volumes()
    struct.pack_into('<H', apsb, tools.APSB_ROLE, tools.ROLES['X'])
    image.put(block, apsb)
    image.map.flush()
    tools.add_volumes(image, [('Hardware', tools.ROLES['H'], False, uuids['Hardware'])])


def assemble(os_image, disk, logical, uuids, mkapfs):
    """Write the system disk DISK (LOGICAL bytes) from Apple's OS container OS_IMAGE: the partition table, the iBoot system
    container and the main container with its added volumes. UUIDS names the volumes' UUIDs. Returns the volume layout."""
    isc, main = geometry(logical)
    tools = volume_tools(mkapfs)
    with open(disk, 'xb') as handle:
        handle.truncate(logical)
        for offset, data in gpt(logical):
            handle.seek(offset)
            handle.write(data)
    with tempfile.TemporaryDirectory(dir=Path(disk).parent) as scratch:
        isc_path = Path(scratch) / 'isc.img'
        isc_container(tools, mkapfs, isc_path, uuids)
        copy_into(isc_path, disk, isc[0])
    copy_into(os_image, disk, main[0])
    image = tools.Image(disk, main[0], main[1])
    tools.add_volumes(image, [('Data', tools.ROLES['D'], False, uuids['Data']),
                              ('Preboot', tools.ROLES['B'], False, uuids['Preboot']),
                              ('VM', tools.ROLES['V'], False, uuids['VM'])], grow_to=main[1], group_with=0)
    image.handle.close()
    return volumes(disk, mkapfs)


def volumes(disk, mkapfs):
    """For each container of the disk, its window and its volumes: index (the Linux driver's vol=), name, role, UUID, group
    UUID and feature flags, read from the latest checkpoint."""
    tools = volume_tools(mkapfs)
    logical = Path(disk).stat().st_size
    result = {}
    for name, (offset, size) in zip(('isc', 'main'), geometry(logical)):
        image = tools.Image(disk, offset, size)
        entries = []
        for index, _, _, apsb in tools.Container(image).volumes():
            role, = struct.unpack_from('<H', apsb, tools.APSB_ROLE)
            entries.append(dict(
                index=index, name=bytes(apsb[tools.APSB_NAME:tools.APSB_NAME + 256]).split(b'\0')[0].decode(), role=role,
                uuid=str(uuid.UUID(bytes=bytes(apsb[tools.APSB_UUID:tools.APSB_UUID + 16]))).upper(),
                group=str(uuid.UUID(bytes=bytes(apsb[tools.APSB_GROUP:tools.APSB_GROUP + 16]))).upper(),
                features=tools.u64(apsb, tools.APSB_FEATURES)))
        image.handle.close()
        result[name] = dict(offset=offset, size=size, volumes=entries)
    return result


def _crc(data):
    return zlib.crc32(bytes(data))


def store_header(pages, present):
    """The store's block 0: a version 1 header for the empty seed of this size, generation 1, with the extension saying the
    store is self-contained and is the system disk."""
    block = bytearray(PAGE)
    struct.pack_into('<8sIIQ32sI', block, 0, b'SHNGDATA', 1, 64, pages, bytes.fromhex(logical_hash(pages * PAGE, [])), 1)
    struct.pack_into('<I', block, 60, _crc(block[:60]))
    struct.pack_into('<8sIIQ', block, 64, b'SHNGEXT1', SELF_CONTAINED | SYSTEM, 0, present)
    struct.pack_into('<I', block, 124, _crc(block[:60] + block[64:124]))
    return bytes(block)


def empty_seed(path, logical):
    """The packed RAM disk the boot bundle carries for the system disk: its size and no pages (the store holds every page)."""
    Path(path).write_bytes(struct.pack('<8sIIQQ', b'DBRDISK1', 1, PAGE, logical, 0))


SPARSE_MAGIC, RAW, DONT_CARE = 0xED26FF3A, 0xCAC1, 0xCAC3
RUN = 1024   # pages per RAW chunk (4 MiB)


def store_image(disk, destination, partition_bytes):
    """The Android sparse image that installs the store of DISK on a partition of PARTITION_BYTES, all but its header: a zero
    header block, the whole bitmap (its clear bits too, over whatever the partition held), and each page that holds data; the
    rest is left as it is. store_header_image writes the header after it. Returns (pages, present pages, SHA-256 of the store's
    header and bitmap)."""
    logical = Path(disk).stat().st_size
    pages = logical // PAGE
    bitmap_blocks = -(-pages // (8 * PAGE))
    blocks = partition_bytes // PAGE
    if logical % MIB or 1 + bitmap_blocks + pages > blocks:
        raise ValueError(f'a disk of {logical} bytes does not fit a store on {partition_bytes} bytes')
    zero = bytes(PAGE)
    bitmap = bytearray(bitmap_blocks * PAGE)
    chunks = 0
    first_page = 1 + bitmap_blocks
    with open(disk, 'rb') as src, open(destination, 'xb') as out:
        out.write(bytes(28))
        out.write(struct.pack('<HHII', RAW, 0, 1 + bitmap_blocks, 12 + (1 + bitmap_blocks) * PAGE))
        meta_at = out.tell()
        out.write(bytes((1 + bitmap_blocks) * PAGE))
        chunks += 1
        cursor = first_page   # the next partition block the image describes
        present = 0

        def skip_to(block):
            nonlocal chunks, cursor
            if block > cursor:
                out.write(struct.pack('<HHII', DONT_CARE, 0, block - cursor, 12))
                chunks += 1
                cursor = block

        def raw(index, run):
            nonlocal chunks, cursor, present
            skip_to(first_page + index)
            out.write(struct.pack('<HHII', RAW, 0, len(run), 12 + len(run) * PAGE))
            out.write(b''.join(run))
            chunks += 1
            cursor += len(run)
            present += len(run)
            for i in range(index, index + len(run)):
                bitmap[i >> 3] |= 1 << (i & 7)

        for start, end in data_ranges(src, logical):
            # Each range starts in a page after the last one written (the data ranges of a file on a 4 KiB block filesystem).
            if first_page + start // PAGE < cursor:
                raise ValueError(f'{disk}: data at byte {start} shares a page with the data before it')
            src.seek(start // PAGE * PAGE)
            index = start // PAGE
            run, run_start = [], None
            while index * PAGE < end:
                data = src.read(min(RUN * PAGE, -(-end // PAGE) * PAGE - index * PAGE))
                for at in range(0, len(data), PAGE):
                    page = data[at:at + PAGE]
                    if page != zero:
                        if run and (run_start + len(run) != index or len(run) == RUN):
                            raw(run_start, run)
                            run = []
                        if not run:
                            run_start = index
                        run.append(page)
                    index += 1
            if run:
                raw(run_start, run)
        skip_to(blocks)
        out.seek(meta_at + PAGE)
        out.write(bitmap)
        out.seek(0)
        out.write(struct.pack('<IHHHHIIII', SPARSE_MAGIC, 1, 0, 28, 12, PAGE, blocks, chunks, 0))
    return pages, present, hashlib.sha256(store_header(pages, present) + bytes(bitmap)).hexdigest()


def store_header_image(destination, partition_bytes, pages, present):
    """The Android sparse image written after store_image's: the store's header in block 0 and nothing else. It describes the
    whole partition (the rest DONT_CARE): given a shorter image, the bootloader writes zeros over the rest of the partition."""
    blocks = partition_bytes // PAGE
    if blocks < 2:
        raise ValueError(f'a partition of {partition_bytes} bytes holds no store')
    with open(destination, 'xb') as out:
        out.write(struct.pack('<IHHHHIIII', SPARSE_MAGIC, 1, 0, 28, 12, PAGE, blocks, 2, 0))
        out.write(struct.pack('<HHII', RAW, 0, 1, 12 + PAGE) + store_header(pages, present))
        out.write(struct.pack('<HHII', DONT_CARE, 0, blocks - 1, 12))
