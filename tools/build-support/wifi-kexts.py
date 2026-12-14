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
WIFI = ERHAI / 'Sm8750Wifi'
driver = runpy.run_path(str(PROJECT / 'tools/build-support/drivers.py'))
WORK.mkdir(exist_ok=True)
subprocess.run([sys.executable, ERHAI / 'board-header.py', PROJECT / 'boards/erhai/board.toml',
                WORK / 'ErhaiWifiBoard.h'], check=True)
includes = [WORK, WIFI, driver['INCLUDE']]
driver['compile_driver']('Sm8750Wifi', [WIFI / 'Sm8750Wifi.cpp', ERHAI / 'WifiFirmware.cpp', WIFI / 'WifiQrtr.c',
                        WIFI / 'WifiProfileFile.c'], includes, descriptor=ERHAI / 'Sm8750Wifi.json')
driver['compile_driver']('Sm8750WifiEthernet', [WIFI / 'Sm8750WifiEthernet.cpp'], includes,
                         descriptor=ERHAI / 'Sm8750WifiEthernet.json')
