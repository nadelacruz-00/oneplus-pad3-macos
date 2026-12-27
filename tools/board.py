# SPDX-License-Identifier: BSD-2-Clause-Patent
"""The board a build is for: boards/erhai, or the directory tools/build --board-dir names. All other code takes the
paths of the board's files, its parameters and its driver modules from here.

A board directory holds board.toml, gop.toml, one device tree source (.dts), status-profile.json5 and modules.toml,
which says where the board's drivers, vendor firmware and pins are and which drivers it has. A uefi.patch there is
applied over firmware/erhai/uefi-erhai.patch."""
import os
from pathlib import Path
import tomllib

REPO = Path(__file__).resolve().parents[1]
DEFAULT = REPO / 'boards/erhai'
DIR = Path(os.environ.get('BOARD_DIR', DEFAULT))   # tools/build --board-dir sets it for the steps it runs
TOML, GOP = DIR / 'board.toml', DIR / 'gop.toml'
DTS, = DIR.glob('*.dts')
UEFI_PATCHES = [REPO / 'firmware/erhai/uefi-erhai.patch', *DIR.glob('uefi.patch')]
CONFIG = tomllib.loads(TOML.read_text())
_manifest = tomllib.loads((DIR / 'modules.toml').read_text())
DRIVERS, FIRMWARE, PINS = (Path(os.path.normpath(DIR / _manifest[name])) for name in ('drivers', 'firmware', 'pins'))
MODULES = tuple(_manifest['modules'])   # what the kernel collection links, in this order
GROUPS = _manifest['group']             # {directory of DRIVERS: what its compile.py builds and what it includes}

# Build containers see this repository at /project, and a board from outside it at /board.
PATHS = tuple(dict.fromkeys((DIR, DRIVERS, FIRMWARE, PINS)))
_OUTSIDE = not DIR.is_relative_to(REPO)
_ROOT = Path(os.path.commonpath(PATHS)) if _OUTSIDE else REPO


def container_path(path):
    return Path('/board' if _OUTSIDE else '/project') / path.relative_to(_ROOT)


def docker_args():
    """What a container run with this repository at /project needs to find the board."""
    if not _OUTSIDE:
        return []
    mounts = [arg for path in PATHS for arg in ('-v', f'{path}:{container_path(path)}:ro')]
    return [*mounts, '-e', f'BOARD_DIR={container_path(DIR)}']
