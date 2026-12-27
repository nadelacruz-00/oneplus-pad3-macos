#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Compile the board's charge-pump driver."""
import json
from pathlib import Path
import runpy

repo = Path('/project')
here = Path(__file__).resolve().parent
work = Path('/build/pump')
drivers = runpy.run_path(str(repo/'tools/build-support/drivers.py'))
board = drivers['BOARD']['CONFIG']
pump = board['power']['pump']
thermistors = {c['name'] for c in board['thermal']['connectors']}
if len(pump['connectors']) != 2 or not set(pump['connectors']) <= thermistors:
    raise ValueError('[power.pump] connectors must name two [thermal] connectors')


def pins(pair):
    return '{%d, %d}' % tuple(pair)


work.mkdir(exist_ok=True)
(work/'ErhaiPumpBoard.h').write_text('\n'.join([
    '// SPDX-License-Identifier: BSD-2-Clause-Patent',
    '// Generated from board.toml [power.pump].',
    '#pragma once',
    '#include <stdint.h>',
    '#include "PumpSession.h"',
    'namespace erhaipump {',
    f'constexpr uint64_t kTlmm = {pump["tlmm"]:#x}ULL;',
    f'constexpr uint8_t kPumpAddress = {pump["address"]:#x};',
    f'constexpr unsigned kPumpPins[2][2] = {{{pins(pump["primary_pins"])}, {pins(pump["secondary_pins"])}}};',
    f'constexpr unsigned kIrqGpio = {pump["irq_gpio"]};',
    f'constexpr Session::Config kSessionConfig = {{{pump["battery_overvoltage_uv"]}, {pump["input_overcurrent_ua"]}}};',
    '// The session\'s connector thermistors (0 battery, 1 USB) by their Sm8750Thermal names.',
    f'constexpr const char *kConnectors[2] = {{{", ".join(json.dumps(n) for n in pump["connectors"])}}};',
    '}', '']))
drivers['compile_driver']('ErhaiPump', [here/'ErhaiPump.cpp'],
                          [here, repo/'drivers/soc/power', here.parent/'charge', work, repo/'drivers/common/tlmm', repo/'drivers/common/usbss'],
                          descriptor=here/'ErhaiPump.json')
