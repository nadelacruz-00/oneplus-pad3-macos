#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Write ErhaiCameraBoard.h, the rails and sensors of CameraHw.h, from [camera] of the board.toml."""
from pathlib import Path
import sys
import tomllib

POSITIONS = {'rear': 'kSm8750CameraRear', 'front': 'kSm8750CameraFront'}


def sensor(s, rails):
    rail = {name: i for i, name in enumerate(rails)}
    supplies, lens = s['supplies'], s.get('lens')
    if s['mount'] % 90 or s['bus'] not in ('cci', 'gpio') or (lens and s['bus'] != 'cci'):
        raise ValueError(f'{s["position"]}: mount {s["mount"]}, bus {s["bus"]}, lens {lens}')
    fields = {
        'position': POSITIONS[s['position']],
        'chip': f'&erhaicamera::{s["chip"]}',
        'address': s['address'],
        'cci': 'true' if s['bus'] == 'cci' else 'false',
        'sda': s['sda'], 'scl': s['scl'], 'mclkPin': s['mclk_gpio'],
        'resetPin': s.get('reset_gpio', 'kNoPin'),
        'resetPpid': 0 if 'reset_gpio' in s else s['reset_ppid'],
        'mclk': s['mclk'], 'phy': s['phy'], 'mount': s['mount'] % 360 // 90,
        'supply': '{%d, %d, %d}' % tuple(rail[supplies[n]] for n in ('dovdd', 'dvdd', 'avdd')),
        'phyRails': '{%d, %d}' % tuple(rail[n] for n in s['phy_supplies']),
        'lens': '{%d, %d, %d}' % (lens['address'], lens['eeprom'], rail[lens['supply']]) if lens else '{}',
    }
    return '{' + ', '.join(f'.{k} = {v}' for k, v in fields.items()) + '}'


def generate(source, target):
    camera = tomllib.loads(Path(source).read_text())['camera']
    rails, sensors = camera['rails'], camera['sensor']
    if len({s['position'] for s in sensors}) != len(sensors):
        raise ValueError('two sensors at one position')
    phy = {name for s in sensors for name in s['phy_supplies']}
    if any(len(rail) != (3 if name in phy else 4) for name, rail in rails.items()):
        raise ValueError('a rail of the cameras alone has a highest voltage, a PHY\'s has none')
    lines = ['// SPDX-License-Identifier: BSD-2-Clause-Patent', '// Generated from board.toml; do not edit.', '#pragma once',
             *(f'#include "{header}"' for header in camera['chips'])]
    for macro, rows in (
            ('RAILS', ['{"%s", %s}' % (name, ', '.join(map(str, rail))) for name, rail in rails.items()]),
            ('SENSORS', [sensor(s, rails) for s in sensors])):
        lines.append(' \\\n  '.join([f'#define ERHAI_CAMERA_{macro}', *(row + ',' for row in rows)]))
    Path(target).parent.mkdir(parents=True, exist_ok=True)
    Path(target).write_text('\n'.join(lines) + '\n')


if __name__ == '__main__':
    generate(*sys.argv[1:])
