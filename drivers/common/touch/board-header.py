#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
from pathlib import Path
import sys
import tomllib

board = tomllib.loads(Path(sys.argv[1]).read_text())
panel = board['display']['panel']
tlmm_ranges = board.get('tlmm', {}).get('reserved_ranges', [[36, 4], [74, 1]])
range_init = ', '.join(f'{{{int(start)}u, {int(count)}u}}' for start, count in tlmm_ranges)
width, height = (int(v) for v in panel['active'])
width_mm, height_mm = (int(v) for v in panel['size_mm'])
pins = []
if touch := board.get('touch'):
    miso, mosi, clk, cs = touch['spi_pins']
    pins = [f'constexpr unsigned miso = {miso}, mosi = {mosi}, clk = {clk}, cs = {cs}, irq = {touch["irq"]};',
            f'constexpr unsigned spiMaxHz = {touch["spi_max_hz"]};']
    for key, value in touch.get('engine', {}).items():
        pins.append(f'constexpr unsigned {key} = {value:#x};' if isinstance(value, int) else
                    f'constexpr unsigned {key}[] = {{{", ".join(map(hex, value))}}};')
lines = [
    '// SPDX-License-Identifier: BSD-2-Clause-Patent',
    '#pragma once',
    '#include <stdint.h>',
    'namespace sm8750touchboard {',
    *pins,
    f'constexpr int32_t panel_width = {width};',
    f'constexpr int32_t panel_height = {height};',
    f'constexpr int32_t panel_width_tenths_mm = {width_mm * 10};',
    f'constexpr int32_t panel_height_tenths_mm = {height_mm * 10};',
    'struct TlmmRange { uint16_t start, count; };',
    f'constexpr TlmmRange tlmm_reserved_ranges[] = {{{range_init}}};',
    f'constexpr unsigned tlmm_reserved_range_count = {len(tlmm_ranges)}u;',
    '}',
    '',
]
Path(sys.argv[2]).write_text('\n'.join(lines))
