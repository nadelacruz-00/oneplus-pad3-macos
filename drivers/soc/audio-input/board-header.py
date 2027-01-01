#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Generate constants for the integrated microphone and its SoundWire links."""
from pathlib import Path
import json
import sys
import tomllib

board = tomllib.loads(Path(sys.argv[1]).read_text())
mic = board['audio']['capture']
lines = ['// SPDX-License-Identifier: BSD-2-Clause-Patent', '#pragma once',
         'namespace erhai::micboard {',
         f"constexpr unsigned tlmm = {board['audio']['tlmm']:#x};"]
for key, value in mic.items():
    if key == 'paths':
        lines.append('struct Path { unsigned amic, adc, bias, dec; };')
        rows = ', '.join('{' + ', '.join(map(str, row)) + '}' for row in value)
        lines.append('constexpr Path paths[] = {' + rows + '};')
    elif isinstance(value, list):
        kind = 'const char *const' if isinstance(value[0], str) else 'unsigned'
        lines.append(f'constexpr {kind} {key}[] = {{' + ', '.join(map(json.dumps, value)) + '};')
    else:
        lines.append(f'constexpr unsigned {key} = {value:#x};')
lines.append(f"constexpr int recording_makeup_q12 = {round(4096 * 10 ** ((mic['recording_gain_db'] - mic['decimator_gain_db']) / 20))};")
lines.append('}')
Path(sys.argv[2]).write_text('\n'.join(lines) + '\n')
