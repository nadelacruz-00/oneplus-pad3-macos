#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Compile the audio DSP's audio client against this kernel."""
from pathlib import Path
import runpy
import subprocess
import sys

repo = Path('/project')
work = Path('/build/audio')
work.mkdir(exist_ok=True)
local = repo / 'drivers/soc'
audio = local / 'audio/Sm8750Audio'
power = local / 'power'
adsp = power / 'Sm8750Power'
drivers = runpy.run_path(str(repo / 'tools/build-support/drivers.py'))
subprocess.run([sys.executable, local/'audio/board-header.py', drivers['BOARD']['TOML'], work/'ErhaiAudioBoard.h'], check=True)
subprocess.run([sys.executable, local/'audio-input/board-header.py', drivers['BOARD']['TOML'], work/'ErhaiMicBoard.h'], check=True)
deps = [work, drivers['INCLUDE']]
subprocess.run([sys.executable, local/'audio/aw-profile.py', work/'AwProfile.h'], check=True)
subprocess.run([sys.executable, local/'audio/speaker-parameters.py', work/'SpeakerParameters.h'], check=True)
drivers['compile_driver']('ErhaiAudio', [*sorted((local/'audio').glob('*.cpp')), *sorted((local/'audio-input').glob('*.cpp')),
                          *(audio/n for n in ('Sm8750Gpr.c','Sm8750AudioReach.c','AudioSequence.c'))],
                          [local/'audio', local/'audio-input', audio, *deps, adsp], descriptor=local/'audio/ErhaiAudio.json')
