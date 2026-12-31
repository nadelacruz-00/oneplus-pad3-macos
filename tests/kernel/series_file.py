#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""series_file.py <directory> <path>...: the files that the patch series adds to XNU, as its last patch leaves them."""
from pathlib import Path
import subprocess
import sys

PATCHES = Path(__file__).resolve().parents[2] / 'kernel/patches/xnu-12377.121.6'


def main():
    out, paths = Path(sys.argv[1]).resolve(), sys.argv[2:]
    subprocess.run(['git', 'init', '-q', str(out)], check=True)
    for name in (PATCHES / 'series').read_text().split('\n'):
        if not name or name.startswith('#'):
            continue
        text = (PATCHES / name).read_text(errors='surrogateescape')
        touched = [path for path in paths if f'\n+++ b/{path}\n' in text or f'\n--- a/{path}\n' in text]
        if touched:
            subprocess.run(['git', '-C', str(out), 'apply', '--whitespace=nowarn', *(f'--include={path}' for path in touched),
                            str(PATCHES / name)], check=True)
    missing = [path for path in paths if not (out / path).exists()]
    if missing:
        sys.exit(f'the series adds no {", ".join(missing)}')


if __name__ == '__main__':
    main()
