# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Input identity of the system disk: what decides its System and Preboot volumes and its layout besides the Mach-O code the
inventory covers. The desktop build rebuilds disk.img when it changes and records it beside disk.img. It is the build's key,
not the installed system's identity: an update reads that from the installed disk itself (system_disk.SystemUpdate). Only
contents and recipe count: not the Data volume's contents (the account, the recipe's files: an installed Data volume is the
user's), and not the host the build ran on (the program that writes files into a volume, apfs_vm.volume_job, or another
host's)."""
import ast
import hashlib
import json
from pathlib import Path
import runpy
import tomllib

REPO = Path(__file__).resolve().parents[1]
STAMP = 'root-inputs.json'


def identity(cryptex_in_system):
    """The pinned Apple images, where the OS cryptex goes, the scripts that lay out the disk and its volumes (their UUIDs and
    the archive options) and the pinned formatter with its patches."""
    build = tomllib.loads((REPO / 'pins/kernel-build.lock.toml').read_text())['desktop_collection']['build']
    apple = {m['component']: m.get('plain_sha256', m['sha256'])
             for m in tomllib.loads((REPO / 'pins/apple.lock.toml').read_text())['member']
             if m['source'] == build and m['component'] in ('OS', 'Cryptex1,SystemOS', 'Cryptex1,AppOS')}
    if len(apple) != 3:
        raise ValueError(f'pins/apple.lock.toml lacks a system image of {build}')
    tools = tomllib.loads((REPO / 'pins/image-tools.lock.toml').read_text())
    files = ['image/system_disk.py', 'image/system-cryptex.sh', 'image/apfs-tools/scripts/apfs-add-volumes.py',
             'image/apfs-tools/scripts/grow-data-store.py']
    files += ['image/' + patch for patch in tools['apfsprogs'].get('patches', [])]
    # Of build_volumes.py only what the system volumes take (the volume UUIDs and the archive options): the rest of that file
    # fills the Data volume and builds the project image, and a change there must not make an upgrade demand a new system.
    # Source text, not ast.unparse: unparse output differs between Python releases, and the key must not.
    source = (REPO / 'image/build_volumes.py').read_text()
    layout = {node.targets[0].id: ast.get_source_segment(source, node.value) for node in ast.parse(source).body
              if isinstance(node, ast.Assign) and len(node.targets) == 1 and isinstance(node.targets[0], ast.Name)
              and node.targets[0].id in ('UUID', 'VOLUME', 'ARCHIVE_OPTIONS')}
    board = runpy.run_path(str(REPO / 'tools/board.py'))['CONFIG']
    record = dict(apple=apple, cryptex_in_system=bool(cryptex_in_system), layout=layout,
                  preboot=board['adt']['chosen']['string']['owner-preboot-uuid'],
                  apfsprogs=tools['apfsprogs']['commit'],
                  files={name: hashlib.sha256((REPO / name).read_bytes()).hexdigest() for name in files})
    return hashlib.sha256(json.dumps(record, sort_keys=True, separators=(',', ':')).encode()).hexdigest()


def disk_stat(path):
    st = Path(path).stat()
    return [st.st_dev, st.st_ino, st.st_size, st.st_mtime_ns]


def record(volumes, value):
    """Record the identity of the disk.img in this volume directory, bound to that file."""
    (volumes / STAMP).write_text(json.dumps(dict(root_inputs_sha256=value, disk_stat=disk_stat(volumes / 'disk.img')),
                                            sort_keys=True) + '\n')


def recorded(path):
    """The recorded identity and disk file, or None when nothing is recorded."""
    return json.loads(Path(path).read_text()) if Path(path).is_file() else None
