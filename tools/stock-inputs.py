#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Collect the stock UEFI configuration and GPU firmware for this board from its Ubuntu over SSH."""
import argparse
import base64
import hashlib
import inspect
import json
import lzma
import os
from pathlib import Path
import re
import runpy
import struct
import subprocess
import tempfile

PROJECT = Path(__file__).resolve().parents[1]
BOARD = runpy.run_path(str(PROJECT / 'tools/board.py'))
UEFI = BOARD['CONFIG']['boot']['firmware']


def firmware_hashes():
    source = BOARD['DRIVERS'] / 'gpu/StockFirmware.h'
    records = re.findall(r'\{"([^"]+)",\s*\d+,\s*\{([^}]*)\}\}', source.read_text())
    if not records:
        raise ValueError(f'No firmware records in {source}')
    return {name: bytes(int(x, 0) for x in values.split(',')).hex() for name, values in records}


def read_device(wanted, need_uefi):
    # Executed on the tablet using only its Python standard library and system tools.
    import base64
    import hashlib
    import json
    from pathlib import Path
    import re
    import shutil
    import subprocess

    result = {}
    if need_uefi:
        sources = ('/proc/cmdline', '/proc/bootconfig', '/proc/device-tree/chosen/bootargs')
        suffixes = set()
        for path in map(Path, sources):
            if path.is_file():
                args = path.read_bytes().replace(b'\0', b' ')
                suffixes.update(re.findall(rb'(?:^|\s)androidboot\.slot_suffix\s*=\s*"?(_[ab])"?(?=\s|$)', args))
        if not suffixes:
            # This ABL can omit slot_suffix when booting Linux. Qualcomm GPT uses
            # bit 50 for the active slot and bit 55 for an unbootable slot.
            for suffix in (b'_a', b'_b'):
                label = '/dev/disk/by-partlabel/boot' + suffix.decode()
                query = subprocess.run(['lsblk', '-dnro', 'PARTFLAGS', label], text=True, stdout=subprocess.PIPE)
                flags = query.stdout.strip()
                if not flags:
                    flags = subprocess.check_output(['sudo', '-n', 'blkid', '-p', '-s', 'PART_ENTRY_FLAGS',
                                                     '-o', 'value', label], text=True).strip()
                value = int(flags, 0)
                if value & (1 << 50) and not value & (1 << 55):
                    suffixes.add(suffix)
        if len(suffixes) != 1:
            raise ValueError('Could not identify a unique active boot slot')
        partition = Path('/dev/disk/by-partlabel/uefi' + suffixes.pop().decode())
        if not partition.is_block_device():
            raise ValueError(f'Missing active UEFI block device: {partition}')
        try:
            data = partition.read_bytes()
        except PermissionError:
            data = subprocess.check_output(['sudo', '-n', 'cat', '--', str(partition)])
        result['uefi'] = base64.b64encode(data).decode()
    for name, digest in wanted.items():
        relative = [Path('sm8750/erhai') / name, Path(name), Path('sm8750') / name]
        for candidate in relative:
            plain = Path('/usr/lib/firmware/qcom') / candidate
            for path in (plain, Path(str(plain) + '.zst')):
                if not path.is_file():
                    continue
                if path.suffix == '.zst':
                    if not shutil.which('zstd'):
                        continue
                    decoded = subprocess.run(['zstd', '-dqc', '--', str(path)], stdout=subprocess.PIPE)
                    if decoded.returncode:
                        continue
                    data = decoded.stdout
                else:
                    data = path.read_bytes()
                if hashlib.sha256(data).hexdigest() == digest:
                    result[name] = base64.b64encode(data).decode()
                    break
            if name in result:
                break
    print(json.dumps(result))


def secpart(uefi):
    decoder = runpy.run_path(str(PROJECT / 'tools/fw-extract-stock-uefi.py'))
    fd = decoder['fd_from_elf'](uefi, UEFI['base'], UEFI['size'])
    context = {'files': []}
    decoder['parse_volume'](fd, 'fd', context)
    matches = [body for entry in context['files'] if decoder['ui_name'](entry) == 'SecParti.cfg'
               for kind, body in entry['sections'] if kind in ('RAW_FILE', 0x19)]
    if len(matches) != 1:
        raise ValueError('Expected one SecParti.cfg in the stock firmware volume')
    return matches[0]


def collect(inputs, host):
    if inputs.resolve().is_relative_to(PROJECT):
        raise ValueError('Choose an inputs directory outside the source repository')
    pins = firmware_hashes()
    hashes = {**pins, 'SecParti.cfg': UEFI['secpart_sha256']}
    paths = {name: inputs / 'firmware' / name for name in pins}
    paths['SecParti.cfg'] = inputs / 'SecParti.cfg'
    missing = {n for n, p in paths.items() if not p.is_file() or hashlib.sha256(p.read_bytes()).hexdigest() != hashes[n]}
    inputs.mkdir(parents=True, exist_ok=True)

    def install(blobs):
        for name, data in blobs.items():
            if name not in missing or hashlib.sha256(data).hexdigest() != hashes[name]:
                raise ValueError(f'Unexpected stock input or digest: {name}')
            dest = paths[name]
            if not dest.parent.resolve().is_relative_to(inputs.resolve()):
                raise ValueError(f'Use a writable directory inside --inputs for {dest.parent}')
            dest.parent.mkdir(parents=True, exist_ok=True)
            with tempfile.NamedTemporaryFile(dir=dest.parent, delete=False) as out:
                out.write(data)
            os.replace(out.name, dest)
            missing.remove(name)
            print(f'{name} verified')

    uefi = inputs / 'uefi.img'
    if 'SecParti.cfg' in missing and uefi.is_file():
        try:
            cfg = secpart(uefi.read_bytes())
        except (ValueError, lzma.LZMAError, struct.error):
            cfg = None
        if cfg and hashlib.sha256(cfg).hexdigest() == hashes['SecParti.cfg']:
            install({'SecParti.cfg': cfg})
    if host and missing:
        selected = {n: pins[n] for n in missing if n in pins}
        code = inspect.getsource(read_device) + f'\nread_device({selected!r}, {"SecParti.cfg" in missing!r})\n'
        raw = subprocess.check_output(['ssh', '-T', '--', host, 'python3 -B -'], input=code.encode())
        blobs = {n: base64.b64decode(b, validate=True) for n, b in json.loads(raw).items()}
        if 'uefi' in blobs:
            blobs['SecParti.cfg'] = secpart(blobs.pop('uefi'))
        install(blobs)
    if missing:
        raise ValueError('Matching inputs still required: ' + ', '.join(sorted(missing)))
    print(f'Stock inputs ready under {inputs}')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--inputs', type=Path, required=True)
    parser.add_argument('--ssh', metavar='USER@TABLET', required=True,
                        help='read the active UEFI and installed firmware from Ubuntu')
    args = parser.parse_args()
    try:
        collect(args.inputs, args.ssh)
    except (OSError, ValueError, lzma.LZMAError, struct.error, subprocess.CalledProcessError) as error:
        parser.exit(1, f'stock-inputs: {error}\n')
