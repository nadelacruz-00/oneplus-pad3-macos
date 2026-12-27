#!/usr/bin/env python3
"""Add volumes to an APFS container, or put another container's volumes in place of some of its own, offline.

  apfs-add-volumes.py info CONTAINER
  apfs-add-volumes.py add CONTAINER [--grow-to BYTES] [--group-with INDEX] VOLUME...

CONTAINER is a raw APFS container (a file, or a block device such as a dm snapshot of one). VOLUME is NAME:ROLE[:OPTION,...] with ROLE
one of the diskutil letters below and OPTIONs `sensitive` (case-sensitive; the default is case-insensitive, as macOS's volumes) and
`uuid=UUID`. --group-with INDEX puts the Data volume (role D) in a volume group with the volume at INDEX of the container (macOS's
System volume): both get the group's UUID (the Data volume's own UUID, as diskutil gives it) and APFS_FEATURE_VOLGRP_SYSTEM_INO_SPACE.

Nothing is written by hand. A volume to add is made empty by apfsprogs' mkapfs in a scratch container; a volume that replaces one
is read from the container it was built in. Either way each of its objects (the volume superblock, the object map and its tree,
the file-system tree, the extent-reference and snapshot-metadata trees) and its file data are moved into blocks free in the latest
checkpoint, in their own order, so the extent-reference tree, which is keyed by block address, keeps its order: physical addresses
are rewritten where they are named, and the virtual objects get new object ids above the container's, so that an object id names
one object in the container. Their transaction ids stay. The volumes they replace are freed.

The change is committed as the next checkpoint, as APFS commits a transaction: the container object map, the changed chunk
bitmaps, chunk-info blocks and internal-pool bitmap are written to free blocks, the ephemeral objects (space manager, reaper,
free queues) into the checkpoint data area and the checkpoint map and superblock into the descriptor area. Nothing the latest
checkpoint uses is written over: until the new checkpoint superblock is written the container is the one it was, and after it
the new one. The free queues keep what they held; freed blocks go straight to the bitmaps. Block 0 is the superblock's copy.
"""
import argparse
import bisect
import importlib.util
import operator
import struct
import subprocess
import tempfile
import uuid
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('grow_data_store', ROOT / 'scripts/grow-data-store.py')
grow = importlib.util.module_from_spec(spec)
spec.loader.exec_module(grow)
PAGE, Image, Checkpoint, bit = grow.PAGE, grow.Image, grow.Checkpoint, grow.bit
MKAPFS = ROOT / 'sources/apfsprogs/mkapfs/mkapfs'

OBJECT_TYPE_NXSB, OBJECT_TYPE_CIB, OBJECT_TYPE_OMAP, OBJECT_TYPE_CHECKPOINT_MAP, OBJECT_TYPE_FS = 0x1, 0x7, 0xb, 0xc, 0xd
OBJ_PHYSICAL = 0x40000000
BTNODE_ROOT, BTNODE_FIXED_KV_SIZE, BTNODE_HASHED, BTNODE_NOHEADER = 1, 4, 8, 0x10
APFS_FEATURE_VOLGRP_SYSTEM_INO_SPACE = 0x10
APFS_FS_UNENCRYPTED = 1
# j_key_t: the object id in the low 60 bits, the record type in the high 4 (Apple File System Reference)
OBJ_ID_MASK, TYPE_SHIFT = (1 << 60) - 1, 60
APFS_TYPE_EXTENT, APFS_TYPE_FILE_EXTENT = 2, 8
EXTENT_LEN_MASK = (1 << 56) - 1   # j_file_extent_val_t.len_and_flags: the length in bytes
CHECKPOINT_MAP_LAST = 1
CPM_ENTRY = 40
# apfs_superblock_t offsets (Apple File System Reference)
APSB_FS_INDEX, APSB_FEATURES, APSB_INCOMPAT, APSB_ALLOC = 36, 40, 56, 88
APSB_OMAP, APSB_ROOT_TREE, APSB_EXTENTREF, APSB_SNAP_META = 128, 136, 144, 152
APSB_SNAPSHOTS, APSB_UUID, APSB_FS_FLAGS, APSB_NAME, APSB_ROLE, APSB_GROUP = 216, 240, 264, 704, 964, 1008
APSB_UNSUPPORTED = {976: 'er_state_oid', 1000: 'snap_meta_ext_oid', 1024: 'integrity_meta_oid', 1032: 'fext_tree_oid', 1048: 'pfkur_tree_oid'}
# nx_superblock_t offsets
NX_NEXT_OID, NX_NEXT_XID, NX_DESC_BLOCKS, NX_DESC_BASE, NX_DESC_NEXT = 88, 96, 104, 112, 128
NX_SPACEMAN, NX_OMAP, NX_REAPER, NX_MAX_FS, NX_FS_OID = 152, 160, 168, 180, 184
# spaceman_phys_t offsets: the main device, the internal pool and its bitmap ring
SM_PER_CHUNK, SM_DEV_FREE, SM_DEV_ADDR, SM_IP_COUNT, SM_IP_BM_SIZE, SM_IP_BM_BASE = 36, 72, 80, 152, 160, 168
SM_IP_FREE_HEAD, SM_IP_XID_OFFSET, SM_IP_BITMAP_OFFSET, SM_IP_FREE_NEXT_OFFSET = 320, 324, 328, 332
IP_BM_INDEX_INVALID = 0xffff
# diskutil apfs addVolume -role letters -> apfs_superblock_t.apfs_role (the roles past Data are N << 6: Update 3, xART 4, Hardware 5,
# Backup 6, Enterprise 9)
ROLES = {'S': 0x1, 'U': 0x2, 'R': 0x4, 'V': 0x8, 'B': 0x10, 'I': 0x20, 'D': 0x40, 'E': 0xc0, 'X': 0x100, 'H': 0x140, 'T': 0x180,
         'Y': 0x240}
ROLE_NAMES = {v: k for k, v in ROLES.items()}
FLETCHER = 0xFFFFFFFF
WEIGHTS = range(PAGE // 4 - 2, 0, -1)


def u64(data, offset):
    return struct.unpack_from('<Q', data, offset)[0]


def checksum(data):
    """fletcher64 of a block from byte 8 (grow-data-store.py's, in closed form): the running sums are the sum of the words and
    the sum of each word times the number of sums it enters."""
    words = memoryview(bytes(data[8:])).cast('I')
    low = sum(words) % FLETCHER
    high = sum(map(operator.mul, words, WEIGHTS)) % FLETCHER
    c0 = FLETCHER - (low + high) % FLETCHER
    return struct.pack('<II', c0, FLETCHER - (low + c0) % FLETCHER)


def seal(data):
    data[:8] = checksum(data)
    return data


class Blocks:
    """Blocks of a container read from an Image (the same interface as a container read elsewhere: read() by the batch)."""

    def __init__(self, image):
        self.image = image

    def read(self, numbers):
        return {n: bytes(self.image.map[n * PAGE:(n + 1) * PAGE]) for n in numbers}

    def data(self, start, count):
        return self.image.map[start * PAGE:(start + count) * PAGE]


def object_block(data, number, kind=None):
    data = bytearray(data)
    if checksum(data) != data[:8]:
        raise SystemExit(f'checksum mismatch at block {number}')
    if kind is not None and struct.unpack_from('<I', data, 24)[0] & 0xffff != kind:
        raise SystemExit(f'block {number}: not object type {kind:#x}')
    return data


def records(node, fixed):
    """[(key offset, key length, value offset, value length)] of a B-tree node; FIXED is the tree's (key size, value size) when
    its keys and values have a fixed size (an index node's values are child object ids)."""
    flags, level, count = struct.unpack_from('<HHI', node, 32)
    toc_off, toc_len = struct.unpack_from('<HH', node, 40)
    keys = 56 + toc_off + toc_len
    values = PAGE - 40 if flags & BTNODE_ROOT else PAGE   # a root node ends with its btree_info
    result = []
    for index in range(count):
        if flags & BTNODE_FIXED_KV_SIZE:
            k, v = struct.unpack_from('<HH', node, 56 + toc_off + 4 * index)
            kl, vl = fixed[0], fixed[1] if level == 0 else 8
        else:
            k, kl, v, vl = struct.unpack_from('<HHHH', node, 56 + toc_off + 8 * index)
        result.append((keys + k, kl, values - v, vl))
    return result


class Node:
    def __init__(self, name, block, data, fixed):
        self.name, self.block, self.data = name, block, data
        self.level = struct.unpack_from('<H', data, 34)[0]
        self.records = records(data, fixed)


def read_tree(source, root, omap=None):
    """Every node of the B-tree at ROOT, read level by level (one batch a level): [Node]. A physical tree names its nodes by
    their address; a virtual one by object id, OMAP {oid: block} giving the address."""
    nodes, names, fixed = [], [root], None
    while names:
        blocks = [omap[n] if omap is not None else n for n in names]
        data = source.read(blocks)
        below = []
        for name, block in zip(names, blocks):
            node = object_block(data[block], block)
            flags, = struct.unpack_from('<H', node, 32)
            if flags & (BTNODE_HASHED | BTNODE_NOHEADER):
                raise SystemExit(f'block {block}: a hashed B-tree node (a sealed volume): unsupported')
            if fixed is None:
                _, _, key_size, value_size = struct.unpack_from('<IIII', node, PAGE - 40)
                fixed = (key_size, value_size)
            nodes.append(Node(name, block, node, fixed))
            if nodes[-1].level:
                below += [u64(node, vo) for _, _, vo, _ in nodes[-1].records]
        names = below
    return nodes


def merge(runs):
    """Sorted (start, count) runs with the overlapping ones joined."""
    merged = []
    for start, count in sorted(runs):
        if merged and start < merged[-1][0] + merged[-1][1]:
            last = merged[-1]
            merged[-1] = (last[0], max(last[1], start + count - last[0]))
        else:
            merged.append((start, count))
    return merged


class Volume:
    """A volume read from SOURCE: its superblock APSB at BLOCK, its object map, extent-reference and snapshot-metadata trees, and
    with FILES its file-system tree. Only what a volume without snapshots, encryption or a seal holds is supported."""

    def __init__(self, source, block, apsb, files=False):
        self.source, self.block, self.apsb = source, block, bytearray(apsb)
        name = self.name
        for offset, field in APSB_UNSUPPORTED.items():
            if u64(apsb, offset):
                raise SystemExit(f'volume {name!r} has {field}: unsupported')
        if u64(apsb, APSB_SNAPSHOTS) or not u64(apsb, APSB_FS_FLAGS) & APFS_FS_UNENCRYPTED:
            raise SystemExit(f'volume {name!r} has snapshots or is encrypted: unsupported')
        self.omap_block = u64(apsb, APSB_OMAP)
        omap = object_block(source.read([self.omap_block])[self.omap_block], self.omap_block, OBJECT_TYPE_OMAP)
        if struct.unpack_from('<I', omap, 36)[0] or u64(omap, 56):
            raise SystemExit(f'volume {name!r}: object map with snapshots: unsupported')
        self.omap = omap
        self.omap_nodes = read_tree(source, u64(omap, 48))
        self.objects = {}   # oid -> (xid, block)
        for node in self.omap_nodes:
            if node.level:
                continue
            for ko, _, vo, _ in node.records:
                oid, xid = struct.unpack_from('<QQ', node.data, ko)
                flags, size, paddr = struct.unpack_from('<IIQ', node.data, vo)
                if flags or size != PAGE or oid in self.objects:
                    raise SystemExit(f'volume {name!r}: object {oid:#x} flags {flags:#x} size {size}: unsupported')
                self.objects[oid] = (xid, paddr)
        self.extref_nodes = read_tree(source, u64(apsb, APSB_EXTENTREF))
        self.extents = []
        for node in self.extref_nodes:
            if not node.level:
                for ko, _, vo, _ in node.records:
                    key, length = u64(node.data, ko), u64(node.data, vo)
                    if key >> TYPE_SHIFT != APFS_TYPE_EXTENT:
                        raise SystemExit(f'volume {name!r}: extent-reference record of type {key >> TYPE_SHIFT}: unsupported')
                    self.extents.append((key & OBJ_ID_MASK, length & OBJ_ID_MASK))
        self.snap_nodes = read_tree(source, u64(apsb, APSB_SNAP_META))
        if any(node.records for node in self.snap_nodes):
            raise SystemExit(f'volume {name!r}: snapshot metadata: unsupported')
        self.fs_nodes = None
        if files:
            self.fs_nodes = read_tree(source, u64(apsb, APSB_ROOT_TREE), {oid: b for oid, (_, b) in self.objects.items()})
        if self.blocks() != u64(apsb, APSB_ALLOC):
            raise SystemExit(f'volume {name!r}: {self.blocks()} blocks found, the volume counts {u64(apsb, APSB_ALLOC)}')

    @property
    def name(self):
        return bytes(self.apsb[APSB_NAME:APSB_NAME + 256]).split(b'\0')[0].decode()

    def metadata(self):
        """The volume's metadata blocks but its superblock (the object map, the trees' nodes)."""
        return ([self.omap_block] + [n.block for n in self.omap_nodes] + [b for _, b in self.objects.values()]
                + [n.block for n in self.extref_nodes] + [n.block for n in self.snap_nodes])

    def blocks(self):
        """Blocks the volume holds, as its superblock counts them (all but the superblock)."""
        return len(self.metadata()) + sum(count for _, count in self.extents)

    def runs(self):
        """Every block of the volume, the superblock included, as sorted runs."""
        return merge([(b, 1) for b in self.metadata() + [self.block]] + self.extents)

    def file_extents(self):
        return [(u64(n.data, vo + 8), -(-(u64(n.data, vo) & EXTENT_LEN_MASK) // PAGE))
                for n in self.fs_nodes if not n.level for ko, _, vo, _ in n.records
                if u64(n.data, ko) >> TYPE_SHIFT == APFS_TYPE_FILE_EXTENT and u64(n.data, vo + 8)]

    def max_xid(self):
        return max([u64(self.apsb, 16), u64(self.omap, 16)] + [xid for xid, _ in self.objects.values()]
                   + [u64(n.data, 16) for n in self.omap_nodes + self.extref_nodes + self.snap_nodes])


def move_volume(volume, txn, index, oid, oid_base):
    """Copy VOLUME (read with its file-system tree) into TXN's container as the volume in slot INDEX, its superblock the container
    object OID: its blocks in free blocks taken in its own order, its virtual objects renumbered from OID_BASE. Returns the next
    free object id."""
    meta = volume.metadata() + [volume.block]
    data = merge(volume.extents + volume.file_extents())
    units = sorted([(b, 1, False) for b in meta] + [(s, n, True) for s, n in data])
    for before, after in zip(units, units[1:]):
        if after[0] < before[0] + before[1]:
            raise SystemExit(f'volume {volume.name!r}: block {after[0]} is both metadata and data')
    targets = txn.place([(s, n) for s, n, _ in units])
    starts = [s for s, _, _ in units]

    def where(block, bound=False):
        i = bisect.bisect_right(starts, block) - 1
        start, count, _ = units[i] if i >= 0 else (block, 0, False)
        if start <= block < start + count:
            return targets[i] + block - start
        if bound and i + 1 < len(units):
            # an index key below its child's first key, between two units: the next unit's place keeps it so
            return targets[i + 1]
        raise SystemExit(f'volume {volume.name!r}: block {block} is not the volume\'s')
    low = min(volume.objects)

    def renumber(old):
        if old not in volume.objects:
            raise SystemExit(f'volume {volume.name!r}: object {old:#x} is not in its object map')
        return old - low + oid_base

    for node in volume.omap_nodes:
        d = node.data
        struct.pack_into('<Q', d, 8, where(node.block))
        for ko, _, vo, _ in node.records:
            struct.pack_into('<Q', d, ko, renumber(u64(d, ko)))
            struct.pack_into('<Q', d, vo if node.level else vo + 8, where(u64(d, vo if node.level else vo + 8)))
        txn.put(where(node.block), d)
    for node in volume.fs_nodes:
        d = node.data
        struct.pack_into('<Q', d, 8, renumber(node.name))
        for ko, _, vo, _ in node.records:
            if node.level:
                struct.pack_into('<Q', d, vo, renumber(u64(d, vo)))
            elif u64(d, ko) >> TYPE_SHIFT == APFS_TYPE_FILE_EXTENT and u64(d, vo + 8):
                struct.pack_into('<Q', d, vo + 8, where(u64(d, vo + 8)))
        txn.put(where(node.block), d)
    for node in volume.extref_nodes:
        d = node.data
        struct.pack_into('<Q', d, 8, where(node.block))
        for ko, _, vo, _ in node.records:
            key = u64(d, ko)
            struct.pack_into('<Q', d, ko, where(key & OBJ_ID_MASK, node.level > 0) | key & ~OBJ_ID_MASK)
            if node.level:
                struct.pack_into('<Q', d, vo, where(u64(d, vo)))
        txn.put(where(node.block), d)
    for node in volume.snap_nodes:
        struct.pack_into('<Q', node.data, 8, where(node.block))
        txn.put(where(node.block), node.data)
    omap = bytearray(volume.omap)
    struct.pack_into('<Q', omap, 8, where(volume.omap_block))
    struct.pack_into('<Q', omap, 48, where(u64(omap, 48)))
    txn.put(where(volume.omap_block), omap)
    apsb = bytearray(volume.apsb)
    struct.pack_into('<QQ', apsb, 8, oid, txn.xid)
    struct.pack_into('<I', apsb, APSB_FS_INDEX, index)
    for offset in (APSB_OMAP, APSB_EXTENTREF, APSB_SNAP_META):
        struct.pack_into('<Q', apsb, offset, where(u64(apsb, offset)))
    struct.pack_into('<Q', apsb, APSB_ROOT_TREE, renumber(u64(apsb, APSB_ROOT_TREE)))
    txn.put(where(volume.block), apsb)
    txn.map_object(oid, where(volume.block))
    struct.pack_into('<Q', txn.sb, NX_FS_OID + 8 * index, oid)
    for (start, count, is_data), target in zip(units, targets):
        if is_data:
            txn.copy(volume.source, start, target, count)
    return max(volume.objects) - low + oid_base + 1


def set_bits(data, first, count, value):
    """Set or clear bits [FIRST, FIRST + COUNT) of a bitmap."""
    end = first + count
    while first < end and first % 8:
        bit(data, first, value)
        first += 1
    whole = (end - first) // 8
    data[first // 8:first // 8 + whole] = (b'\xff' if value else b'\0') * whole
    first += 8 * whole
    while first < end:
        bit(data, first, value)
        first += 1


def zero_runs(data, bits):
    """(first, count) of each run of clear bits among the first BITS of a bitmap."""
    free = ~int.from_bytes(data, 'little') & ((1 << bits) - 1)
    position = 0
    while free:
        skip = (free & -free).bit_length() - 1
        free >>= skip
        position += skip
        run = (~free & (free + 1)).bit_length() - 1
        yield position, run
        free >>= run
        position += run


def without(runs, held):
    """RUNS less the blocks of HELD, both (start, count) in block order."""
    for start, count in runs:
        end = start + count
        for first, length in held:
            if first < end and start < first + length:
                if start < first:
                    yield start, first - start
                start = first + length
        if start < end:
            yield start, end - start


class Transaction:
    """The next checkpoint of the container read through SOURCE (read()). Changes are collected, not written: put() objects,
    copy() file data, free() blocks; commit() lays out the checkpoint and returns what to write (writes), apart from what
    commits it (the checkpoint superblock and block 0's copy). XID_FLOOR: the transaction id must exceed it (the objects moved
    in keep theirs). HELD: runs of free blocks in block order that hold something else until the commit: nothing is placed there."""

    def __init__(self, source, xid_floor=0, held=()):
        self.source, self.held = source, held
        block0 = object_block(source.read([0])[0], 0, OBJECT_TYPE_NXSB)
        self.desc_blocks, self.data_blocks = struct.unpack_from('<II', block0, NX_DESC_BLOCKS)
        self.desc_base, self.data_base = struct.unpack_from('<qq', block0, NX_DESC_BASE)
        if self.desc_blocks & 0x80000000:
            raise SystemExit('checkpoint descriptor area not contiguous: unsupported')
        area = source.read(range(self.desc_base, self.desc_base + self.desc_blocks))
        latest = None
        for number, data in area.items():
            if data[32:36] == b'NXSB' and checksum(data) == data[:8] and (latest is None or u64(data, 16) > u64(latest[1], 16)):
                latest = (number, data)
        self.sb = bytearray(latest[1])
        self.old_xid = u64(self.sb, 16)
        self.xid = max(self.old_xid, xid_floor) + 1
        self.desc_next, self.data_next, self.desc_index, self.desc_len, self.data_index, self.data_len = \
            struct.unpack_from('<IIIIII', self.sb, NX_DESC_NEXT)
        # the ephemeral objects, in the order of the checkpoint map
        self.ephemeral = []
        for k in range(self.desc_len - 1):
            number = self.desc_base + (self.desc_index + k) % self.desc_blocks
            cpm = object_block(area[number], number, OBJECT_TYPE_CHECKPOINT_MAP)
            for e in range(struct.unpack_from('<I', cpm, 36)[0]):
                mapping = bytearray(cpm[40 + CPM_ENTRY * e:40 + CPM_ENTRY * (e + 1)])
                if struct.unpack_from('<I', mapping, 8)[0] != PAGE:
                    raise SystemExit('an ephemeral object of more than one block: unsupported')
                self.ephemeral.append(mapping)
        where = {u64(m, 24): u64(m, 32) for m in self.ephemeral}
        objects = source.read(where.values())
        self.objects = {oid: object_block(objects[b], b) for oid, b in where.items()}
        self.sm = self.objects[u64(self.sb, NX_SPACEMAN)]
        sm = self.sm
        self.per_chunk, = struct.unpack_from('<I', sm, SM_PER_CHUNK)
        cib_count, cab_count = struct.unpack_from('<II', sm, 64)
        if cab_count or struct.unpack_from('<I', sm, SM_IP_BM_SIZE)[0] != 1:
            raise SystemExit('chunk-address blocks or a multi-block internal-pool bitmap: unsupported')
        addresses = struct.unpack_from(f'<{cib_count}Q', sm, struct.unpack_from('<I', sm, SM_DEV_ADDR)[0])
        cibs = source.read(addresses)
        self.cibs = [[a, object_block(cibs[a], a, OBJECT_TYPE_CIB)] for a in addresses]
        self.chunks = []   # [cib index, entry offset]
        for index, (_, cib) in enumerate(self.cibs):
            self.chunks += [[index, 40 + 32 * i] for i in range(struct.unpack_from('<I', cib, 36)[0])]
        self._bitmaps = None
        self.dirty = set()
        self.freed = []
        self.ip_count, = struct.unpack_from('<Q', sm, SM_IP_COUNT)
        self.ip_bm_base, self.ip_base = struct.unpack_from('<QQ', sm, SM_IP_BM_BASE)
        offset = self.sm16(SM_IP_BITMAP_OFFSET, 0)
        ring = self.ip_bm_base + offset
        self.ip_bitmap = bytearray(source.read([ring])[ring])
        self.ip_freed = []
        self.omap_block = u64(self.sb, NX_OMAP)
        self.omap = object_block(source.read([self.omap_block])[self.omap_block], self.omap_block, OBJECT_TYPE_OMAP)
        if struct.unpack_from('<I', self.omap, 36)[0] or u64(self.omap, 56):
            raise SystemExit('container object map with snapshots: unsupported')
        (leaf,) = read_tree(source, u64(self.omap, 48))
        if leaf.level:
            raise SystemExit('container object map of more than one node: unsupported')
        self.leaf = leaf
        self.entries = {}   # oid -> (xid, block): the latest version of each
        for ko, _, vo, _ in leaf.records:
            oid, xid = struct.unpack_from('<QQ', leaf.data, ko)
            if xid <= self.old_xid and (oid not in self.entries or xid > self.entries[oid][0]):
                self.entries[oid] = (xid, u64(leaf.data, vo + 8))
        self.writes = {}
        self.copies = []

    @property
    def bitmaps(self):
        """The chunk bitmaps, read when first wanted: a chunk without one is all free. They must agree with the space manager's
        counts, as apfsck requires: what is placed in a block wrongly read as free overwrites a file."""
        if self._bitmaps is None:
            chunks = [self.chunk(c) for c in range(len(self.chunks))]
            maps = self.source.read([address for *_, address in chunks if address])
            self._bitmaps = [bytearray(maps[address]) if address else bytearray(PAGE) for *_, address in chunks]
            for (_, start, count, free, _), bitmap in zip(chunks, self._bitmaps):
                found = sum(n for _, n in zero_runs(bitmap, count))
                if found != free:
                    raise SystemExit(f'the container counts {free} free blocks from block {start} on and its bitmap has {found}')
            if (total := sum(free for *_, free, _ in chunks)) != u64(self.sm, SM_DEV_FREE):
                raise SystemExit(f'the container counts {u64(self.sm, SM_DEV_FREE)} free blocks and its chunks {total}')
        return self._bitmaps

    def sm16(self, field, index):
        offset, = struct.unpack_from('<I', self.sm, field)
        return struct.unpack_from('<H', self.sm, offset + 2 * index)[0]

    def chunk(self, c):
        """(xid, address, blocks, free, bitmap address) of chunk C."""
        cib, at = self.chunks[c]
        return struct.unpack_from('<QQIIQ', self.cibs[cib][1], at)

    def volumes(self):
        """[(index in nx_fs_oid, oid, block, superblock)] of the container's volumes."""
        slots = struct.unpack_from('<I', self.sb, NX_MAX_FS)[0]
        oids = [(i, u64(self.sb, NX_FS_OID + 8 * i)) for i in range(slots)]
        oids = [(i, oid) for i, oid in oids if oid]
        data = self.source.read([self.entries[oid][1] for _, oid in oids])
        return [(i, oid, self.entries[oid][1], object_block(data[self.entries[oid][1]], self.entries[oid][1], OBJECT_TYPE_FS))
                for i, oid in oids]

    def reaping(self, oids):
        """Whether the reaper is deleting an object of OIDS (or of a volume of OIDS), or has one in its reap lists
        (nx_reaper_phys_t, nx_reap_list_phys_t). An idle reaper keeps one empty reap list."""
        reaper = self.objects[u64(self.sb, NX_REAPER)]
        if u64(reaper, 80) in oids or u64(reaper, 88) in oids:   # nr_fs_oid, nr_oid: what it deletes now
            return True
        listed = u64(reaper, 48)   # nr_head
        while listed:
            reap = self.objects[listed]
            index, = struct.unpack_from('<I', reap, 52)   # nrl_first
            for _ in range(struct.unpack_from('<I', reap, 48)[0]):   # nrl_count
                entry = 64 + 40 * index
                if u64(reap, entry + 16) in oids or u64(reap, entry + 24) in oids:   # nrle_fs_oid, nrle_oid
                    return True
                index, = struct.unpack_from('<I', reap, entry)   # nrle_next
            listed = u64(reap, 32)   # nrl_next
        return False

    def next_oid(self):
        oid = u64(self.sb, NX_NEXT_OID)
        struct.pack_into('<Q', self.sb, NX_NEXT_OID, oid + 1)
        return oid

    def free_runs(self):
        """The runs of free blocks that are not held, in block order."""
        return without(self.unused_runs(), self.held)

    def unused_runs(self):
        """The runs of free blocks, in block order, joined across chunks."""
        run = None
        for c in range(len(self.chunks)):
            _, address, count, _, _ = self.chunk(c)
            for first, length in zero_runs(self.bitmaps[c], count):
                if run and run[0] + run[1] == address + first:
                    run[1] += length
                else:
                    if run:
                        yield tuple(run)
                    run = [address + first, length]
        if run:
            yield tuple(run)

    def mark(self, start, count, value):
        while count:
            c = start // self.per_chunk
            _, address, _, _, _ = self.chunk(c)
            n = min(count, address + self.per_chunk - start)
            set_bits(self.bitmaps[c], start - address, n, value)
            self.dirty.add(c)
            start += n
            count -= n

    def place(self, units):
        """Blocks for UNITS [(source start, count)] in their order: each unit in one run of blocks free in the latest
        checkpoint, after the one before it. Returns the first block of each, marked used."""
        runs = self.free_runs()
        targets, run = [], (0, 0)
        for _, count in units:
            while run[1] < count:
                run = next(runs, None)
                if run is None:
                    raise SystemExit(f'not enough free space in the container: {len(targets)} of {len(units)} runs placed; '
                                     f'{sum(n for _, n in units[len(targets):])} more blocks wanted')
            targets.append(run[0])
            run = (run[0] + count, run[1] - count)
        for (_, count), target in zip(units, targets):
            self.mark(target, count, 1)
        return targets

    def free(self, runs):
        """Free RUNS [(start, count)] at the commit: until then they stay used, so nothing taken here is written over them."""
        self.freed += runs

    def put(self, block, data):
        self.writes[block] = bytes(seal(data))

    def copy(self, source, start, target, count):
        self.copies.append((source, start, target, count))

    def map_object(self, oid, block):
        self.entries[oid] = (self.xid, block)

    def ip_allocate(self):
        for index in range(self.ip_count):
            if not bit(self.ip_bitmap, index):
                bit(self.ip_bitmap, index, 1)
                return self.ip_base + index
        raise SystemExit('the internal pool is full')

    def commit(self):
        """Lay out the checkpoint. Returns (writes, commit): {block: data} to write first, then the checkpoint superblock and its
        copy in block 0, which make the checkpoint the latest. Data to copy is in self.copies."""
        xid, sm = self.xid, self.sm
        # the container object map, written anew with its entries; the old one freed
        omap_block, leaf_block = self.place([(0, 1), (0, 1)])
        leaf = bytearray(self.leaf.data)
        write_leaf(leaf, sorted((oid, x, 0, PAGE, b) for oid, (x, b) in self.entries.items()))
        struct.pack_into('<QQ', leaf, 8, leaf_block, xid)
        self.put(leaf_block, leaf)
        omap = bytearray(self.omap)
        struct.pack_into('<QQ', omap, 8, omap_block, xid)
        struct.pack_into('<Q', omap, 48, leaf_block)
        self.put(omap_block, omap)
        self.freed += [(self.omap_block, 1), (self.leaf.block, 1)]
        struct.pack_into('<Q', self.sb, NX_OMAP, omap_block)
        for start, count in self.freed:
            for c in range(start // self.per_chunk, (start + count - 1) // self.per_chunk + 1):
                _, address, _, _, _ = self.chunk(c)
                first, last = max(start, address), min(start + count, address + self.per_chunk)
                used = int.from_bytes(self.bitmaps[c], 'little') >> (first - address) & ((1 << (last - first)) - 1)
                if used != (1 << (last - first)) - 1:
                    raise SystemExit(f'blocks {first}..{last - 1} are not all used: not freed')
            self.mark(start, count, 0)
        # each changed chunk bitmap and chunk-info block in a new internal-pool block; the old ones freed
        free_change = 0
        changed_cibs = set()
        for c in sorted(self.dirty):
            _, address, count, free, old = self.chunk(c)
            now = sum(n for _, n in zero_runs(self.bitmaps[c], count))
            free_change += now - free
            new = self.ip_allocate()
            self.writes[new] = bytes(self.bitmaps[c])
            if old:
                self.ip_freed.append(old)
            cib, at = self.chunks[c]
            struct.pack_into('<QQIIQ', self.cibs[cib][1], at, xid, address, count, now, new)
            changed_cibs.add(cib)
        struct.pack_into('<Q', sm, SM_DEV_FREE, u64(sm, SM_DEV_FREE) + free_change)
        addresses, = struct.unpack_from('<I', sm, SM_DEV_ADDR)
        for cib in sorted(changed_cibs):
            old, data = self.cibs[cib]
            new = self.ip_allocate()
            struct.pack_into('<QQ', data, 8, new, xid)
            self.put(new, data)
            self.ip_freed.append(old)
            struct.pack_into('<Q', sm, addresses + 8 * cib, new)
        for block in self.ip_freed:
            bit(self.ip_bitmap, block - self.ip_base, 0)
        # the internal-pool bitmap in the next block of its ring (linux-apfs-rw's apfs_write_single_ip_bitmap): the current one
        # to the tail of the free list, the head taken
        free_next, = struct.unpack_from('<I', sm, SM_IP_FREE_NEXT_OFFSET)
        head, tail = struct.unpack_from('<HH', sm, SM_IP_FREE_HEAD)
        current = self.sm16(SM_IP_BITMAP_OFFSET, 0)
        struct.pack_into('<H', sm, free_next + 2 * tail, current)
        tail = current
        offset, head = head, struct.unpack_from('<H', sm, free_next + 2 * head)[0]
        struct.pack_into('<H', sm, free_next + 2 * offset, IP_BM_INDEX_INVALID)
        struct.pack_into('<HH', sm, SM_IP_FREE_HEAD, head, tail)
        struct.pack_into('<H', sm, struct.unpack_from('<I', sm, SM_IP_BITMAP_OFFSET)[0], offset)
        struct.pack_into('<Q', sm, struct.unpack_from('<I', sm, SM_IP_XID_OFFSET)[0], xid)
        self.writes[self.ip_bm_base + offset] = bytes(self.ip_bitmap)
        # the ephemeral objects after the latest checkpoint's in the data area, then the checkpoint map and superblock
        count = len(self.ephemeral)
        if count > self.data_blocks - self.data_len or (-(-count // 101) + 1) > self.desc_blocks - self.desc_len:
            raise SystemExit('the checkpoint areas have no room for a second checkpoint')
        for k, mapping in enumerate(self.ephemeral):
            block = self.data_base + (self.data_next + k) % self.data_blocks
            data = self.objects[u64(mapping, 24)]
            struct.pack_into('<Q', data, 16, xid)
            self.put(block, data)
            struct.pack_into('<Q', mapping, 32, block)
        maps = [self.ephemeral[i:i + 101] for i in range(0, count, 101)]
        for k, chunk in enumerate(maps):
            block = self.desc_base + (self.desc_next + k) % self.desc_blocks
            cpm = bytearray(PAGE)
            struct.pack_into('<QQII', cpm, 8, block, xid, OBJ_PHYSICAL | OBJECT_TYPE_CHECKPOINT_MAP, 0)
            struct.pack_into('<II', cpm, 32, CHECKPOINT_MAP_LAST if k == len(maps) - 1 else 0, len(chunk))
            for e, mapping in enumerate(chunk):
                cpm[40 + CPM_ENTRY * e:40 + CPM_ENTRY * (e + 1)] = mapping
            self.put(block, cpm)
        sb = self.sb
        struct.pack_into('<Q', sb, 16, xid)
        struct.pack_into('<Q', sb, NX_NEXT_XID, xid + 1)
        desc_index, data_index = self.desc_next, self.data_next
        struct.pack_into('<IIIIII', sb, NX_DESC_NEXT, (desc_index + len(maps) + 1) % self.desc_blocks,
                         (data_index + count) % self.data_blocks, desc_index, len(maps) + 1, data_index, count)
        seal(sb)
        commit = {self.desc_base + (desc_index + len(maps)) % self.desc_blocks: bytes(sb), 0: bytes(sb)}
        return self.writes, commit

    def apply(self, image):
        """Write the committed transaction into IMAGE, the container it read: the data and the objects, then the superblocks."""
        writes, commit = self.commit()
        for source, start, target, count in self.copies:
            image.map[target * PAGE:(target + count) * PAGE] = source.data(start, count)
        for group in (writes, commit):
            for block, data in group.items():
                image.map[block * PAGE:(block + 1) * PAGE] = data
            image.map.flush()


class Container:
    """The latest checkpoint of IMAGE's container: its superblock and its volumes."""

    def __init__(self, image):
        self.image = image
        self.cp = Checkpoint(image)
        self.sb = self.cp.sb

    @property
    def xid(self):
        return self.cp.xid

    def volumes(self):
        """[(index in nx_fs_oid, oid, block, superblock)] of the volumes, at their latest object-map version."""
        return Transaction(Blocks(self.image)).volumes()


def write_leaf(node, entries):
    """Lay ENTRIES out anew in the object-map root leaf NODE: keys from the start of the key area, values from the end of the value
    area, both in key order, the free space between them (mkapfs's layout); the table of contents keeps its reserved length."""
    toc_off, toc_len = struct.unpack_from('<HH', node, 40)
    if 4 * len(entries) > toc_len:
        raise SystemExit(f'{len(entries)} object-map entries do not fit the node\'s table of contents ({toc_len} bytes)')
    keys = 56 + toc_off + toc_len
    values_end = PAGE - 40
    space = values_end - keys
    if 32 * len(entries) > space:
        raise SystemExit(f'{len(entries)} object-map entries do not fit one node')
    node[56:values_end] = bytes(values_end - 56)
    for index, (oid, xid, flags, size, paddr) in enumerate(entries):
        struct.pack_into('<HH', node, 56 + toc_off + 4 * index, 16 * index, 16 * (index + 1))
        struct.pack_into('<QQ', node, keys + 16 * index, oid, xid)
        struct.pack_into('<IIQ', node, values_end - 16 * (index + 1), flags, size, paddr)
    struct.pack_into('<I', node, 36, len(entries))
    struct.pack_into('<HH', node, 44, 16 * len(entries), space - 32 * len(entries))   # btn_free_space
    struct.pack_into('<HHHH', node, 48, 0xffff, 0, 0xffff, 0)                        # no key or value free lists (BTOFF_INVALID)
    struct.pack_into('<Q', node, PAGE - 40 + 24, len(entries))                        # btree_info: bt_key_count


def empty_volume(path, name, sensitive, volume_uuid):
    """An empty volume made by mkapfs in a scratch container at PATH: the Volume, read with its file-system tree."""
    with open(path, 'wb') as handle:
        handle.truncate(64 << 20)
    # mkapfs gives the root directory its own euid and egid: run as root of a user namespace, so it is root:wheel as on a Mac
    subprocess.run(['unshare', '-r', str(MKAPFS), *(['-s'] if sensitive else []), '-L', name, '-u', volume_uuid, str(path)], check=True,
                   stdout=subprocess.DEVNULL)
    source = Blocks(Image(path))
    (_, _, block, apsb), = Transaction(source).volumes()
    return Volume(source, block, apsb, files=True)


def role_volumes(image):
    """role -> (index, UUID text) of each volume of the container in IMAGE (the index is the Linux driver's vol=)."""
    result = {}
    for index, _, _, apsb in Container(image).volumes():
        role, = struct.unpack_from('<H', apsb, APSB_ROLE)
        result.setdefault(role, (index, str(uuid.UUID(bytes=bytes(apsb[APSB_UUID:APSB_UUID + 16]))).upper()))
    return result


def info(args):
    txn = Transaction(Blocks(Image(args.container)))
    sb, sm = txn.sb, txn.sm
    print(f'container xid {txn.old_xid} blocks {u64(sb, 40)} free {u64(sm, SM_DEV_FREE)} next_oid {u64(sb, NX_NEXT_OID):#x} '
          f'object map entries {len(txn.entries)}')
    for index, oid, block, apsb in txn.volumes():
        name = bytes(apsb[APSB_NAME:APSB_NAME + 256]).split(b'\0')[0].decode()
        role, = struct.unpack_from('<H', apsb, APSB_ROLE)
        print(f'  {index}: {name!r} role {ROLE_NAMES.get(role, hex(role))} oid {oid:#x} block {block} '
              f'uuid {uuid.UUID(bytes=bytes(apsb[APSB_UUID:APSB_UUID + 16]))} group {uuid.UUID(bytes=bytes(apsb[APSB_GROUP:APSB_GROUP + 16]))} '
              f'features {u64(apsb, APSB_FEATURES):#x} incompat {u64(apsb, APSB_INCOMPAT):#x} alloc {u64(apsb, APSB_ALLOC)}')


def add(args):
    specs = []
    for text in args.volume:
        name, role, *options = text.split(':')
        options = ','.join(options).split(',') if options else []
        if role not in ROLES:
            raise SystemExit(f'{text}: role {role} is none of {"".join(ROLES)}')
        volume_uuid = next((o[5:] for o in options if o.startswith('uuid=')), None) or str(uuid.uuid4()).upper()
        specs.append((name, ROLES[role], 'sensitive' in options, volume_uuid))
    add_volumes(Image(args.container), specs, args.grow_to, args.group_with)


def set_group(apsb, group):
    struct.pack_into('<Q', apsb, APSB_FEATURES, u64(apsb, APSB_FEATURES) | APFS_FEATURE_VOLGRP_SYSTEM_INO_SPACE)
    apsb[APSB_GROUP:APSB_GROUP + 16] = group.bytes


def add_volumes(image, specs, grow_to=None, group_with=None):
    """SPECS: (name, role, case-sensitive, UUID text) of each volume to add to the container in IMAGE."""
    # everything that can refuse is checked before the first write: the volume slots (as many as the grown container allows), the
    # blocks (place), the volume group's member
    txn = Transaction(Blocks(image))
    slots = struct.unpack_from('<I', txn.sb, NX_MAX_FS)[0]
    free = [i for i in range(slots) if not u64(txn.sb, NX_FS_OID + 8 * i)] + list(range(slots, grow.max_volumes(grow_to)
                                                                                         if grow_to else slots))
    if len(free) < len(specs):
        raise SystemExit(f'room for {len(free)} more volumes, {len(specs)} wanted')
    member = [v for v in txn.volumes() if v[0] == group_with]
    if group_with is not None and not member:
        raise SystemExit(f'no volume {group_with}')
    group = None
    if group_with is not None:
        data = [s for s in specs if s[1] == ROLES['D']]
        if len(data) != 1:
            raise SystemExit('--group-with needs exactly one Data volume (role D)')
        group = uuid.UUID(data[0][3])
    if grow_to:
        grow.grow_container(image, grow_to // PAGE)
    txn = Transaction(Blocks(image))
    put_volumes(txn, specs, group, group_with)
    txn.apply(image)
    print(f'{len(specs)} volumes added in checkpoint {txn.xid}, {len(txn.writes) + 2} blocks written')


def put_volumes(txn, specs, group=None, group_with=None):
    """The empty volumes SPECS, as add_volumes takes them, into the free slots of TXN's container."""
    free = [i for i in range(struct.unpack_from('<I', txn.sb, NX_MAX_FS)[0]) if not u64(txn.sb, NX_FS_OID + 8 * i)]
    if group:
        (_, oid, block, apsb), = [v for v in txn.volumes() if v[0] == group_with]
        set_group(apsb, group)
        struct.pack_into('<Q', apsb, 16, txn.xid)
        new, = txn.place([(0, 1)])
        txn.put(new, apsb)
        txn.map_object(oid, new)
        txn.free([(block, 1)])
    with tempfile.TemporaryDirectory() as scratch:
        for number, (name, role, sensitive, volume_uuid) in enumerate(specs):
            volume = empty_volume(Path(scratch) / f'{number}.img', name, sensitive, volume_uuid)
            struct.pack_into('<H', volume.apsb, APSB_ROLE, role)
            if group and role == ROLES['D']:
                set_group(volume.apsb, group)
            oid = txn.next_oid()
            index = free[number]
            next_oid = move_volume(volume, txn, index, oid, u64(txn.sb, NX_NEXT_OID))
            struct.pack_into('<Q', txn.sb, NX_NEXT_OID, next_oid)
            print(f'volume {index} {name!r} role {ROLE_NAMES.get(role, hex(role))} uuid {volume_uuid} oid {oid:#x}')


def replaceable(txn, slots):
    """{slot index: (object id, Volume)} of the volumes in SLOTS of TXN's container; refused when they cannot be replaced."""
    current = {index: (oid, block, apsb) for index, oid, block, apsb in txn.volumes() if index in slots}
    if txn.reaping({oid for oid, _, _ in current.values()}):
        raise SystemExit('the container\'s reaper is still deleting objects of the volumes to replace: start macOS once and '
                         'let it finish')
    return {index: (oid, Volume(txn.source, block, apsb)) for index, (oid, block, apsb) in current.items()}


def replace_volumes(target, sources, held=()):
    """A transaction of the container read through TARGET that puts each volume of SOURCES {slot index: Volume read with its
    file-system tree} in that slot in place of the volume there, which is freed; the slot keeps its object id. The other volumes
    stay where they are, and nothing is placed in the runs HELD. Returns the Transaction, not yet committed."""
    floor = max(volume.max_xid() for volume in sources.values())
    txn = Transaction(target, xid_floor=floor, held=held)
    old = replaceable(txn, sources)
    next_oid = u64(txn.sb, NX_NEXT_OID)
    for index, volume in sorted(sources.items()):
        next_oid = move_volume(volume, txn, index, old[index][0], next_oid)
        txn.free(old[index][1].runs())
    struct.pack_into('<Q', txn.sb, NX_NEXT_OID, next_oid)
    return txn


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest='command', required=True)
    p = sub.add_parser('info')
    p.add_argument('container')
    p.set_defaults(func=info)
    p = sub.add_parser('add')
    p.add_argument('container')
    p.add_argument('--grow-to', type=int)
    p.add_argument('--group-with', type=int)
    p.add_argument('volume', nargs='+')
    p.set_defaults(func=add)
    args = parser.parse_args()
    args.func(args)


if __name__ == '__main__':
    main()
