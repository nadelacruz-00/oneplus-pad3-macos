#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Compile the DisplayPort driver."""
from pathlib import Path
import runpy
import sys
here = Path(__file__).resolve().parent
drivers = runpy.run_path('/project/tools/build-support/drivers.py')
repo = Path('/project')
work = Path('/build/dp')
work.mkdir(exist_ok=True)
(work/'DpBoard.h').write_text('\n'.join([
    '// SPDX-License-Identifier: BSD-2-Clause-Patent',
    '// Generated from board.toml [display.external].',
    '#pragma once',
    f'constexpr bool kExternalDisplay = {str("external" in drivers["BOARD"]["CONFIG"]["display"]).lower()};', '']))
drivers['run'](sys.executable, here/'dp-phy-tables.py', 'header', here, work/'DpQmpTables.h')
drivers['compile_driver']('Sm8750Dp', [here/'Sm8750Dp.cpp'], [here, work], descriptor=here/'Sm8750Dp.json')
