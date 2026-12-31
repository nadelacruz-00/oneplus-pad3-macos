#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Compile the native service using the pinned build environment."""
from pathlib import Path
import runpy
here = Path(__file__).resolve().parent
drivers = runpy.run_path('/project/tools/build-support/drivers.py')
mask = drivers['BOARD']['CONFIG']['adt']['chosen']['erhai-torch']['u64']['channel-mask']
drivers['compile_driver']('Sm8750Torch', [here/'Sm8750Torch.cpp'],
    [here, drivers['INCLUDE']], [f'SM8750_TORCH_CHANNEL_MASK={mask:#x}'], descriptor=here/'Sm8750Torch.json')
