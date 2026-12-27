# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Inventory final APFS bytes, construct their trust cache, and gate boot payloads."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import uuid
import tomllib

import apfs_vm

from packed_ramdisk import regions

# The system disk's APFS volume roles (apfs-add-volumes.py ROLES): Apple's System volume as OS, Preboot, Data and VM.
VOLUME_ROLES = {'OS': 0x1, 'Preboot': 0x10, 'Data': 0x40, 'VM': 0x8}


def prepare_scanner(work):
    work = Path(work).resolve()
    work.mkdir(parents=True, exist_ok=True)
    project = Path(__file__).resolve().parents[1]
    prebuilt = os.environ.get('APFS_PREBUILT_DIR')
    if prebuilt:
        pdir = Path(prebuilt)
        meta_path = pdir / 'host-tools.json'
        if not meta_path.is_file():
            raise ValueError(f'Prebuilt host tools missing host-tools.json: {pdir}')
        meta = json.loads(meta_path.read_text())
        if meta.get('macho_inventory_sha256') != file_sha256(project / 'image/macho_inventory.c'):
            raise ValueError(f'Prebuilt macho-inventory does not match image/macho_inventory.c')
        scanner = pdir / 'macho-inventory'
        expected = meta.get('files', {}).get('macho-inventory')
        if not expected or not scanner.is_file() or file_sha256(scanner) != expected:
            raise ValueError(f'Prebuilt macho-inventory missing or digest mismatch in {pdir}')
        return scanner
    image = tomllib.loads((project / 'pins/kernel-build.lock.toml').read_text())['container']['image']
    cpus = str(min(2, os.cpu_count() or 1))
    subprocess.run(['docker', 'run', '--rm', '--platform', 'linux/amd64', '--network', 'none', '--user', f'{os.getuid()}:{os.getgid()}',
                    '--memory', '2g', '--cpus', cpus, '-v', f'{project}:/project:ro', '-v', f'{work}:/work', image,
                    'gcc', '-O2', '-static', '/project/image/macho_inventory.c', '-o', '/work/macho-inventory'], check=True)
    return work / 'macho-inventory'


def inventory_records(path):
    records = []
    with Path(path).open('rb') as f:
        if f.read(8) != b'MACHINV1':
            raise ValueError(f'{path}: incomplete Mach-O inventory')
        while True:
            header = f.read(20)
            if len(header) != 20:
                raise ValueError(f'{path}: truncated inventory')
            length, cpu, sub, kind, size = struct.unpack('<5I', header)
            if not length:
                break
            name = f.read(length).decode('utf-8', 'surrogateescape')
            blob = f.read(size)
            if len(blob) != size:
                raise ValueError(f'{name}: truncated signature')
            directories = []
            if size:
                magic, total, count = struct.unpack_from('>III', blob)
                if magic != 0xfade0cc0 or total > size or 12 + count * 8 > total:
                    raise ValueError(f'{name}: invalid embedded signature')
                for i in range(count):
                    slot, at = struct.unpack_from('>II', blob, 12 + i * 8)
                    if at + 8 > total:
                        raise ValueError(f'{name}: invalid signature slot')
                    tag, n = struct.unpack_from('>II', blob, at)
                    if at + n > total:
                        raise ValueError(f'{name}: invalid signature length')
                    if tag != 0xfade0c02:
                        continue
                    if n < 44:
                        raise ValueError(f'{name}: short CodeDirectory')
                    algorithm = blob[at + 37]
                    hashes = {1: 'sha1', 2: 'sha256', 3: 'sha256', 4: 'sha384'}
                    if algorithm not in hashes:
                        raise ValueError(f'{name}: unsupported CodeDirectory hash {algorithm}')
                    digest = hashlib.new(hashes[algorithm], blob[at:at+n]).digest()[:20]
                    directories.append((algorithm, digest.hex()))
            # XNU prefers full SHA-256 over truncated SHA-256, and SHA-384 over either.
            rank = {1: 1, 3: 2, 2: 3, 4: 4}
            best = max(directories, key=lambda d: rank[d[0]]) if directories else (0, None)
            records.append(dict(path=name, cpu=cpu, subtype=sub, filetype=kind, hash_type=best[0], cdhash=best[1]))
    return records


def root_stat(path):
    st = Path(path).stat()
    return [st.st_dev, st.st_ino, st.st_size, st.st_mtime_ns]


def root_matches(inventory, root_image, *, binding=None):
    current = binding['root_stat'] if binding else root_stat(root_image)
    return inventory['root_stat'] == current


def disk_volumes(path, layout=None):
    """(label, vol=, window) of each volume of the system disk the inventory covers: Apple's System volume as OS, Preboot (the
    cryptexes) and Data, all in the main container (LAYOUT, by default disk.json beside the disk)."""
    layout = (layout or json.loads((Path(path).parent / 'disk.json').read_text()))['main']
    with Path(path).open('rb') as disk:
        size = os.lseek(disk.fileno(), 0, os.SEEK_END)
    if size < layout['offset'] + layout['size']:
        raise ValueError('Expected the system disk that disk.json describes')
    roles = {v['role']: v['index'] for v in layout['volumes']}
    return [(label, roles[VOLUME_ROLES[label]], (layout['offset'], layout['size'])) for label in ('OS', 'Preboot', 'Data')]


def file_sha256(path):
    if path is None:
        return None
    with Path(path).open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def input_stamp(st):
    return (st.st_dev, st.st_ino, st.st_size, st.st_mtime_ns, st.st_ctime_ns)


def stable_digest(path):
    with Path(path).open('rb') as stream:
        stamp = input_stamp(os.fstat(stream.fileno()))
        digest = hashlib.file_digest(stream, 'sha256').hexdigest()
        require_stamp(path, stamp)
    return stamp, digest


def require_stamp(path, stamp):
    if input_stamp(Path(path).stat()) != stamp:
        raise ValueError(f'{path}: image changed while building its trust inventory')


def root_binding(root_image):
    return dict(root_stat=root_stat(root_image), root_platform='linux', root_sha256=None)


def write_inventory(path, record):
    with tempfile.NamedTemporaryFile(mode='w', dir=path.parent, delete=False) as stream:
        staged = Path(stream.name)
        try:
            stream.write(json.dumps(record, indent=2) + '\n')
            stream.close()
            staged.replace(path)
        finally:
            staged.unlink(missing_ok=True)


def scan(root_image, data_seed, work, scanner, root_inventory=None, project_image=None, tools=None, layout=None):
    work = Path(work)
    work.mkdir(parents=True, exist_ok=True)
    return _scan(root_image, data_seed, work, scanner, root_inventory, project_image, work, tools, layout)


def _scan(root_image, data_seed, work, scanner, root_inventory, project_image, scratch, tools=None, layout=None):
    """ROOT_IMAGE is the system disk; DATA_SEED the empty seed the boot bundle carries for it (bound, never scanned). TOOLS
    runs the scan (apfs_vm: a guest by default); LAYOUT is the disk's (disk.json beside the disk by default)."""
    packed = [('Project', project_image)] if project_image else []
    unpacked = []
    for name, source in packed:
        target = scratch / f'scan-{name.lower()}.img'
        blob = Path(source).read_bytes()
        logical, extents = regions(blob)
        with target.open('wb') as f:
            f.truncate(logical)
            for offset, block in extents:
                f.seek(offset); f.write(block)
        unpacked.append(target)
    volumes = [] if root_inventory else disk_volumes(root_image, layout)
    labels = [name for name, _, _ in volumes] + [name for name, _ in packed]
    outputs = [scratch / (name + '.inventory') for name in labels]
    disks = [(root_image, False) for _ in volumes] + [(p, False) for p in unpacked]
    options = [f'ro,vol={index}' for _, index, _ in volumes] + ['ro' for _ in packed]
    for p in outputs:
        with p.open('wb') as f:
            f.truncate(1024 << 20)
    count = len(disks)
    disks += [(p, True) for p in outputs]
    script = ''
    for i, name in enumerate(labels):
        mount = '/image/' + name
        script += f'mkdir -p {mount}\nmount -t apfs -o {options[i]} /dev/vd{chr(97+i)} {mount}\n'
        script += f'{apfs_vm.q(scanner)} {mount} > /dev/vd{chr(97+count+i)}\numount {mount}\n'
    original = apfs_vm._binaries
    apfs_vm._binaries = lambda: [*original(), Path(scanner)]
    try:
        if tools is None:
            tools = apfs_vm.Tools(work)
            guest = tools.work / ('guest-' + tools.release)
            if guest.is_dir():
                tools.kernel_image = guest / 'boot' / ('vmlinuz-' + tools.release)
        apfs_vm.job(tools, 'macho-inventory', script, disks, work / 'inventory.log',
                    timeout=1800, ranges={i: window for i, (_, _, window) in enumerate(volumes)})
    finally:
        apfs_vm._binaries = original
        for target in unpacked:
            target.unlink(missing_ok=True)
    binding = root_binding(root_image)
    project_hash = file_sha256(project_image)
    seed_hash = file_sha256(data_seed)
    records = [r for p in outputs for r in inventory_records(p)]
    if root_inventory:
        root = json.loads(Path(root_inventory).read_text())
        if not root_matches(root, root_image):
            raise ValueError('Root image changed since the supplied inventory')
        records = root['records'] + records
    else:
        write_inventory(work / 'root-inventory.json', dict(**binding,
            records=[r for r in records if not r['path'].startswith('/image/Project/')]))
    inventory = dict(**binding, seed_sha256=seed_hash, project_sha256=project_hash, records=records)
    _, excluded = signable_records(records)
    write_inventory(work / 'non-user-executable.json', excluded)
    write_inventory(work / 'inventory.json', inventory)
    return inventory


def modules(blob):
    count, = struct.unpack_from('<I', blob)
    if count < 1 or 4 + 4*count > len(blob):
        raise ValueError('Invalid trust-cache module table')
    starts = struct.unpack_from(f'<{count}I', blob, 4)
    if starts[0] != 4 + 4*count or list(starts) != sorted(set(starts)):
        raise ValueError('Invalid trust-cache offsets')
    return [blob[a:b] for a, b in zip(starts, (*starts[1:], len(blob)))]


def trusted(blob):
    hashes = set()
    for module in modules(blob):
        version, _, count = struct.unpack_from('<I16sI', module)
        if version != 2 or len(module) != 24 + 24*count:
            raise ValueError('Expected version-2 trust cache')
        for i in range(count):
            at = 24 + 24*i
            hashes.add((module[at:at+20].hex(), module[at+20]))
    return hashes


def signable_records(records):
    # Inventory every slice. Unsigned GPU executables and boot-kernel images
    # have no AMFI CodeDirectory; do not manufacture a userspace hash for them.
    # A foreign unsigned FAT slice is not selected when a signed ARM64 slice
    # exists. An unsigned ARM64 userspace image always fails the gate.
    arm64 = {r['path'] for r in records if r['cpu'] == 0x100000c and r['cdhash']}
    checked, excluded = [], []
    for r in records:
        reason = None
        if not r['cdhash']:
            if r['cpu'] == 0x1000013 and r['filetype'] == 13:
                reason = 'MH_GPU_EXECUTE shader (GPU ISA)'
            elif r['path'].startswith('/image/OS/System/Library/Kernels/') and (r['subtype'] & 0x40000000 or r['cpu'] == 0x1000007):
                reason = 'boot kernel image (IMG4 authentication, no AMFI CodeDirectory)'
            elif r['cpu'] in (7, 0x1000007) and r['path'] in arm64:
                reason = 'unselected x86 FAT slice; signed ARM64 slice checked'
        if reason:
            excluded.append(dict(r, reason=reason))
        else:
            checked.append(r)
    return checked, excluded


def make_trust(records, base):
    records, _ = signable_records(records)
    missing = [r for r in records if not r['cdhash']]
    if missing:
        raise ValueError('Unsigned Mach-O files: ' + ', '.join(r['path'] for r in missing))
    entries = sorted({(r['cdhash'], r['hash_type']) for r in records} - trusted(base))
    raw = b''.join(bytes.fromhex(h) + bytes([t, 0, 0, 0]) for h, t in entries)
    identifier = uuid.uuid5(uuid.NAMESPACE_URL, 'onepluspad-2pro-macos:' + hashlib.sha256(raw).hexdigest())
    own = struct.pack('<I16sI', 2, identifier.bytes, len(entries)) + raw
    layers = [own, *modules(base)]
    starts = []; at = 4 + 4*len(layers)
    for layer in layers:
        starts.append(at); at += len(layer)
    return struct.pack(f'<{len(layers)+1}I', len(layers), *starts) + b''.join(layers)


def payload(path):
    blob = Path(path).read_bytes()
    if blob.startswith(b'ANDROID!'):
        # A payload begins with four sizes and a 1024-byte command line, then an MH_FILESET KC.
        start = 0
        while True:
            pos = blob.find(b'\xcf\xfa\xed\xfe', start)
            if pos < 1040:
                if pos < 0: raise ValueError(f'{path}: no boot payload')
                start = pos + 4; continue
            if struct.unpack_from('<I', blob, pos+12)[0] == 12:
                sizes = struct.unpack_from('<4I', blob, pos-1040)
                if all(sizes) and pos-1040+1040+sum(sizes) <= len(blob):
                    blob = blob[pos-1040:]; break
            start = pos + 4
    sizes = struct.unpack_from('<4I', blob)
    parts = []; at = 1040
    for n in sizes:
        parts.append(blob[at:at+n]); at += n
    if at > len(blob) or len(parts[3]) != sizes[3]:
        raise ValueError(f'{path}: truncated payload')
    return parts


def gate(inventory, root_image, data_seed, images, project_image=None):
    if not root_matches(inventory, root_image):
        raise ValueError('Root image changed after signing inventory')
    seed = Path(data_seed).read_bytes()
    project = Path(project_image).read_bytes() if project_image else b''
    if inventory['seed_sha256'] != hashlib.sha256(seed).hexdigest():
        raise ValueError('Disk seed changed after signing inventory')
    if inventory.get('project_sha256') != (hashlib.sha256(project).hexdigest() if project_image else None):
        raise ValueError('Project image changed after signing inventory')
    embedded = seed + project
    records, excluded = signable_records(inventory['records'])
    if images:
        print(f"Inventory: {len(inventory['records'])} Mach-O slices; {len(excluded)} non-user-executable slices recorded separately")
    failed = []
    for image in images:
        parts = payload(image)
        if parts[2] != embedded:
            raise ValueError(f'{image}: embedded Data or project image differs from the scanned ones')
        hashes = trusted(parts[3])
        absent = [r for r in records if (r['cdhash'], r['hash_type']) not in hashes]
        for r in absent:
            print(f"MISSING {image}: {r['path']} cpu={r['cpu']:#x} cdhash={r['cdhash'] or 'UNSIGNED'}")
        print(f"{'FAIL' if absent else 'PASS'} {image}: {len(records)} Mach-O slices, {len(absent)} missing")
        failed += absent
    return not failed


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--root-image', type=Path, required=True)
    p.add_argument('--data-seed', type=Path, required=True)
    p.add_argument('--project-image', type=Path, help='packed project image carried after the Data seed')
    p.add_argument('--work', type=Path)
    p.add_argument('--scanner', type=Path)
    p.add_argument('--inventory', type=Path, help='reuse a scan bound to the unchanged root image and Data seed')
    p.add_argument('--root-inventory', type=Path)
    p.add_argument('--write-trustcache', type=Path)
    p.add_argument('--base-trustcache', type=Path)
    p.add_argument('--boot-image', action='append', default=[], type=Path)
    a = p.parse_args()
    if a.inventory:
        inventory = json.loads(a.inventory.read_text())
        gate(inventory, a.root_image, a.data_seed, [], a.project_image)
    else:
        if not a.work or not a.scanner:
            p.error('scanning requires --work and --scanner')
        inventory = scan(a.root_image, a.data_seed, a.work, a.scanner, a.root_inventory, a.project_image)
    if a.write_trustcache:
        if not a.base_trustcache:
            p.error('--write-trustcache requires --base-trustcache')
        a.write_trustcache.write_bytes(make_trust(inventory['records'], a.base_trustcache.read_bytes()))
    if a.boot_image and not gate(inventory, a.root_image, a.data_seed, a.boot_image, a.project_image):
        raise SystemExit(1)

if __name__ == '__main__':
    main()
