#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""The one Wi-Fi driver accepts the files every model's installation gets: each digest tools/build-support/wifi.py
places is in the header the driver is compiled with (#512: OPD2415 got its own bdwlan.elf, which the driver refused)."""
from pathlib import Path
import runpy
import tomllib

ROOT = Path(__file__).resolve().parents[4]
board = tomllib.loads((ROOT / 'boards/erhai/board.toml').read_text())
header = runpy.run_path(str(ROOT / 'drivers/soc/wifi/board-header.py'))
defines = dict(line.split(' ', 1) for line in header['generate'](board).replace('\\\n', ' ').splitlines()
               if line.startswith('#define ERHAI_WIFI_') for line in [line.removeprefix('#define ')])
firmware = runpy.run_path(str(ROOT / 'tools/build-support/wifi.py'))['firmware']
models = [v['name'] for v in board['variants']]
assert any(v.get('wifi_firmware') for v in board['variants'])
for model in models:
    for f in firmware(model):
        entry = f'{{"{f["name"]}", {f["size"]}, {header["digest"](f["sha256"])}}}'
        assert entry in defines['ERHAI_WIFI_IMAGES'] or entry in defines['ERHAI_WIFI_MODEL_IMAGES'], (model, f['name'])
# The other drivers read a board's pins and rails from the header before its Wi-Fi firmware is known.
bare = header['generate'](dict(board, wifi={k: v for k, v in board['wifi'].items() if k != 'firmware'}))
assert header['generate'](board).startswith(bare) and 'ERHAI_WIFI_RAILS' in bare and 'ERHAI_WIFI_AMSS' not in bare
print(f'PASS: the driver pins the Wi-Fi files of {", ".join(models)}')
