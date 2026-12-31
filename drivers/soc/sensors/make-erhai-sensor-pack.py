#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Copyright (c) 2026, UniXNU contributors and Leo Zhang. All rights reserved.
# Origin: https://github.com/lenzhang/UniXNU-xiaomipad8pro, 3365412ecd7bfe63fd7a7c83e309a25c8bec6119
"""Build a private sensor pack from the installed erhai-sensors ROM configuration,
a copy of this unit's persist (sensors, and media/aw_cali*.bin of its speakers) and a copy of its soc0 attributes."""
import argparse
import os
import struct
import tempfile
from pathlib import Path, PurePosixPath

MAX_ENTRIES = 8192
MAX_NAMES = 0x100000
MAX_PACK = 4 << 20
SOC_ATTRS = ("hw_platform", "platform_subtype", "platform_subtype_id",
             "platform_version", "soc_id", "revision")


def fail(message):
    raise SystemExit(message)

def pack(files):
    """The bytes of a pack (SensorsPack.h) of {absolute path: bytes}; every parent directory listed."""
    directories = {'/'}
    for path in files:
        parent = PurePosixPath(path).parent
        while str(parent) != '/':
            directories.add(str(parent))
            parent = parent.parent
    clash = directories & set(files)
    if clash:
        fail('both a file and a directory: ' + ', '.join(sorted(clash)))
    names = sorted(directories | set(files), key=lambda text: text.encode())
    if len(names) > MAX_ENTRIES:
        fail(f'{len(names)} entries, the kernel takes {MAX_ENTRIES}')
    area, offsets = b'', {}
    for name in names:
        encoded = name.encode()
        if len(encoded) >= 256:
            fail(f'path too long: {name}')
        offsets[name] = len(area)
        area += encoded + b'\0'
    if len(area) > MAX_NAMES:
        fail(f'{len(area)} bytes of names, the kernel takes {MAX_NAMES}')
    at = 32 + 24 * len(names) + len(area)
    table, data = b'', []
    for name in names:
        if name in directories:
            table += struct.pack('<QQII', 0, 0, offsets[name], 1)
        else:
            body = files[name]
            table += struct.pack('<QQII', at, len(body), offsets[name], 0)
            data.append(body)
            at += len(body)
    head = table + area
    header = b'SSCPACK1' + struct.pack('<IIQII', len(names), len(area), at, sum(head) & 0xffffffff, 0)
    return header + head + b''.join(data)


def regular(path):
    if path.is_symlink() or not path.is_file():
        fail("Expected a regular input file")
    return path.read_bytes()


def add_tree(files, root, prefix):
    if root.is_symlink() or not root.is_dir():
        fail("Expected an input directory")
    count = 0
    for path in sorted(root.rglob("*")):
        if path.is_symlink():
            fail("Symlinks are not accepted in sensor inputs")
        if not path.is_dir():
            files[prefix + "/" + path.relative_to(root).as_posix()] = regular(path)
            count += 1
    if not count:
        fail("Empty sensor input directory")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--rom-config", type=Path,
                        default=Path("/usr/share/erhai-sensors/hexagonrpcd/sensors"))
    parser.add_argument("--persist", type=Path, required=True, help="copy of persist")
    parser.add_argument("--soc0", type=Path, required=True, help="directory with the board's soc0 attributes")
    parser.add_argument("--out", type=Path, default=Path.home() / ".cache/erhai-sensors/erhai-sensors.pack")
    args = parser.parse_args()
    output = args.out.absolute()
    if output.parent.resolve().is_relative_to(Path(__file__).resolve().parents[3]):
        fail("Choose a private output outside the project checkout")
    rom = args.rom_config
    files = {"/vendor/etc/sensors/sns_reg_config": regular(rom / "sns_reg.conf")}
    add_tree(files, rom / "config", "/vendor/etc/sensors/config")
    add_tree(files, rom / "odm-config", "/odm/etc/sensor/config")
    if any(p not in files for p in ("/vendor/etc/sensors/config/json.lst", "/odm/etc/sensor/config/json_list")):
        fail("Missing sensor configuration list")
    registry = args.persist / "sensors/registry"
    if registry.is_symlink():
        fail("Expected a local registry directory")
    prefix = "/mnt/vendor/persist/sensors/registry"
    add_tree(files, registry / "registry", prefix + "/registry")
    for name in ("sns_reg_version", "parsed_file_list.csv", "file1", "file2"):
        if (registry / name).exists():
            files[prefix + "/" + name] = regular(registry / name)
    for path in sorted((args.persist / "media").glob("aw_cali*.bin")):
        files["/mnt/vendor/persist/media/" + path.name] = regular(path)
    for name in SOC_ATTRS:
        files["/sys/devices/soc0/" + name] = regular(args.soc0 / name)
    blob = pack(files)
    if len(blob) > MAX_PACK:
        fail("Sensor pack exceeds the loader's 4 MiB limit")
    output.parent.mkdir(mode=0o700, parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=output.parent, delete=False) as tmp:
        try:
            tmp.write(blob)
            tmp.close()
            os.replace(tmp.name, output)
        finally:
            Path(tmp.name).unlink(missing_ok=True)
    print(f"Sensor pack: {len(files)} files, {len(blob)} bytes")


if __name__ == "__main__":
    main()
