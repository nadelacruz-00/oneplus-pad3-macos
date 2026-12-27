#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Compile the driver of the board's two KTZ8868 backlight controllers."""
from pathlib import Path
import runpy
import subprocess
import sys

here = Path(__file__).resolve().parent
drivers = runpy.run_path('/project/tools/build-support/drivers.py')
include = drivers['INCLUDE']
include.mkdir(parents=True, exist_ok=True)
subprocess.run([sys.executable, here / 'generate.py', drivers['BOARD']['TOML'], include / 'ErhaiBacklightBoard.h'], check=True)
drivers['compile_driver']('ErhaiBacklight', [here / 'Backlight.cpp'], [include], descriptor=here / 'ErhaiBacklight.json')
