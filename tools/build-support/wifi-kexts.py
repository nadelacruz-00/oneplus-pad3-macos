#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Compile both WCN7860 native modules against the current kernel's compiler recipes."""
from pathlib import Path
import runpy
import subprocess
import sys

PROJECT = Path('/project')
ERHAI = PROJECT / 'drivers/soc/wifi'
WORK = Path('/build/wifi')
WIFI = ERHAI / 'PianoWifi'
driver = runpy.run_path(str(PROJECT / 'tools/build-support/drivers.py'))
WORK.mkdir(exist_ok=True)
subprocess.run([sys.executable, ERHAI / 'board-header.py', PROJECT / 'boards/erhai/board.toml',
                WORK / 'ErhaiWifiBoard.h'], check=True)
includes = [WORK, WIFI, ERHAI / 'include', PROJECT / 'drivers/soc/power/include', driver['INCLUDE']]
driver['compile_driver']('PianoWifi', [WIFI / 'PianoWifi.cpp', ERHAI / 'WifiFirmware.cpp', WIFI / 'WifiQrtr.c',
                        WIFI / 'WifiProfileFile.c'], includes, descriptor=ERHAI / 'PianoWifi.json')
driver['compile_driver']('PianoWifiEthernet', [WIFI / 'PianoWifiEthernet.cpp'], includes,
                         descriptor=ERHAI / 'PianoWifiEthernet.json')
