#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Compile the driver of the board's NT36536 touch and pen controller."""
from pathlib import Path
import runpy
import subprocess
import sys
import tomllib

here = Path(__file__).resolve().parent
drivers = runpy.run_path('/project/tools/build-support/drivers.py')
include = drivers['INCLUDE']
include.mkdir(parents=True, exist_ok=True)
common = drivers['DRIVERS'] / 'common/touch'
subprocess.run([sys.executable, common / 'board-header.py', drivers['BOARD']['TOML'], include / 'TouchBoard.h'], check=True)
name, = drivers['BOARD']['GROUPS']['touch']['firmware']
pins = tomllib.loads((drivers['BOARD']['PINS'] / 'vendor-firmware.lock.toml').read_text())['file']
image, = [f for f in pins if f['path'] == name]
(include / 'TouchFirmware.h').write_text(f'''// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>
namespace erhai {{
constexpr char firmwarePath[] = "/Library/Firmware/{name}";
constexpr unsigned imageSize = {image['size']};
constexpr uint8_t digest[] = {{{', '.join(f'{v:#04x}' for v in bytes.fromhex(image['sha256']))}}};
}}
''')
drivers['compile_driver']('ErhaiTouch', [here / 'Nt36536.cpp', here / 'SpiEngine.cpp', drivers['DRIVERS'] / 'soc/qup/QupDma.cpp', common / 'TouchScreen.cpp'], [include, common],
                          ['U:TARGET_OS_OSX', 'TARGET_OS_OSX=1'], here / 'ErhaiTouch.json')
