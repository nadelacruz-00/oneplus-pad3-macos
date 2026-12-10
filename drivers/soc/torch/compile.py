#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Compile the native service using the pinned build environment."""
from pathlib import Path
import runpy
here = Path(__file__).resolve().parent
drivers = runpy.run_path('/project/tools/build-support/drivers.py')
drivers['compile_driver']('Sm8750Torch', [here/'Sm8750Torch.cpp'],
    [here, here.parent/'power/include', drivers['INCLUDE']], descriptor=here/'Sm8750Torch.json')
