#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Compile the board's charge-pump driver."""
import json
from pathlib import Path
import runpy
import tomllib

repo = Path('/project')
here = Path(__file__).resolve().parent
work = Path('/build/pump')
board = tomllib.loads((repo/'boards/erhai/board.toml').read_text())
pump = board['power']['pump']
usbss = board['usb']['host']
thermistors = {c['name'] for c in board['thermal']['connectors']}
if len(pump['connectors']) != 2 or not set(pump['connectors']) <= thermistors:
    raise ValueError('[power.pump] connectors must name two [thermal] connectors')
# The stock project id selects the session's fast-path limits (ChargeLimits.h); none: the session is never ready.
project = board['installer']['project_id']
if not project.isdigit():
    raise ValueError('[installer] project_id must be a decimal project id')
variants = {'unknown': 0, 'maxim': 1, 'bq27541': 2}   # ChargeLimits.h limits::Variant
variant = board['power'].get('stock_variant', 'unknown')
if variant not in variants:
    raise ValueError('[power] stock_variant must be one of ' + ', '.join(variants))


def pins(pair):
    return '{%d, %d}' % tuple(pair)


work.mkdir(exist_ok=True)
(work/'ErhaiPumpBoard.h').write_text('\n'.join([
    '// SPDX-License-Identifier: BSD-2-Clause-Patent',
    '// Generated from boards/erhai/board.toml [power.pump] and [usb.host].',
    '#pragma once',
    '#include <stdint.h>',
    '#include "PumpSession.h"',
    'namespace erhaipump {',
    f'constexpr uint64_t kTlmm = {pump["tlmm"]:#x}ULL;',
    f'constexpr uint8_t kPumpAddress = {pump["address"]:#x};',
    f'constexpr unsigned kPumpPins[2][2] = {{{pins(pump["primary_pins"])}, {pins(pump["secondary_pins"])}}};',
    f'constexpr unsigned kIrqGpio = {pump["irq_gpio"]};',
    f'constexpr unsigned kUsbssPins[2] = {pins(pump["usbss_pins"])};',
    f'constexpr uint8_t kUsbssAddress = {usbss["sbu_i2c_address"]:#x};',
    f'constexpr Session::Config kSessionConfig = {{{pump["battery_overvoltage_uv"]}, {pump["input_overcurrent_ua"]}, '
    f'erhaipower::limits::forProject({int(project)}u, {variants[variant]}u)}};',
    '// The session\'s connector thermistors (0 battery, 1 USB) by their Sm8750Thermal names.',
    f'constexpr const char *kConnectors[2] = {{{", ".join(json.dumps(n) for n in pump["connectors"])}}};',
    '}', '']))
drivers = runpy.run_path(str(repo/'tools/build-support/drivers.py'))
package = drivers['PACKAGE']
drivers['compile_driver']('ErhaiPump', [here/'ErhaiPump.cpp'],
                          [here, here.parent, work, repo/'drivers/common/tlmm', package/'common'],
                          descriptor=here/'ErhaiPump.json')
