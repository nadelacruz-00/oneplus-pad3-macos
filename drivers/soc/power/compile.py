#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Compile the board's PMIC GLINK battery and USB-C observer."""
import hashlib
import json
from pathlib import Path
import runpy
import tomllib

repo = Path('/project')
work = Path('/build/audio')
source = work / 'source/package'
here = Path(__file__).resolve().parent
pin = tomllib.loads((repo/'pins/power.lock.toml').read_text())
for name, digest in pin['publisher']['sha256'].items():
    if hashlib.sha256((source/'PianoPower'/name).read_bytes()).hexdigest() != digest:
        raise SystemExit(f'Power input mismatch: {name}')
toml = tomllib.loads((repo/'boards/erhai/board.toml').read_text())
board = toml['power']
if board['battery_layout'] != 'oplus' or not 1 <= board['ucsi_connector'] <= 127:
    raise ValueError('Unsupported battery layout or UCSI connector')
# The stock project id (oplusboot.prjname, checked by the installer) selects the fast-path limits
# (ChargeLimits.h limits::forProject); an id without a profile gets no pump session.
project = toml['installer']['project_id']
if not project.isdigit():
    raise ValueError('[installer] project_id must be a decimal project id')
# ChargeLimits.h limits::Variant; absent (OPD2413) or "unknown": no OPD2415 pump session.
variants = {'unknown': 0, 'maxim': 1, 'bq27541': 2}
variant = board.get('stock_variant', 'unknown')
if variant not in variants:
    raise ValueError('[power] stock_variant must be one of ' + ', '.join(variants))
(work/'ErhaiPowerBoard.h').write_text(
    '// SPDX-License-Identifier: BSD-2-Clause-Patent\n'
    f'#define ERHAI_PMIC_CHANNEL {json.dumps(board["glink_channel"])}\n'
    f'#define ERHAI_UCSI_CONNECTOR {board["ucsi_connector"]}\n'
    f'#define ERHAI_FIXED_PD_MV {board["fixed_pd_mv"]}\n'
    f'#define ERHAI_PD_INPUT_MAX_UA {board["fixed_pd_max_input_ua"]}\n'
    f'#define ERHAI_PUMP_SOURCE_5V_UA {board["pump_source_5v_input_ua"]}\n'
    f'#define ERHAI_OTG_BOOST_MA {board["otg_boost_ma"]}\n'
    f'#define ERHAI_PROJECT_ID {int(project)}u\n'
    f'#define ERHAI_STOCK_VARIANT {variants[variant]}u\n')
drivers = runpy.run_path(str(repo/'tools/build-support/drivers.py'))
drivers['compile_driver']('ErhaiPower',
    [here/'ErhaiPower.cpp', here/'PowerSource.cpp', here/'protocol/BatteryBattmgr.c',
     source/'PianoPower/PortEvents.c'],
    [here, here/'protocol', work, source/'include', source/'PianoPower'],
    descriptor=here/'ErhaiPower.json')
