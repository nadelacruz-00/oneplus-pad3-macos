#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Generate the board's connector thermistor channels for Sm8750Thermal."""
import json
from pathlib import Path
import sys
import tomllib

ROLES = ('connector', 'connector2')
connectors = tomllib.loads(Path(sys.argv[1]).read_text())['thermal']['connectors']
rows = [f'    {{{json.dumps(c["name"])}, {json.dumps(c["label"])}, "", {c["reg"]:#x}, Gen::gen{c["gen"]}, '
        f'{c["decimation"]}, {c["settle_us"]}, Role::{role}}},' for c, role in zip(connectors, ROLES, strict=True)]
Path(sys.argv[2]).write_text('\n'.join([
    '// SPDX-License-Identifier: BSD-2-Clause-Patent',
    '// Generated from boards/erhai/board.toml [thermal].',
    '#pragma once',
    'namespace sm8750thermal::adc {',
    'constexpr ChannelDesc connectors[] = {', *rows, '};', '}', '']))
