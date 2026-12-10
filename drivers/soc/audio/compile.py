#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Compile the remote processor service and its audio client against this kernel."""
from pathlib import Path
import runpy
import subprocess
import sys

repo = Path('/project')
work = Path('/build/audio')
work.mkdir(exist_ok=True)
local = repo / 'drivers/soc'
audio = local / 'audio/PianoAudio'
power = local / 'power'
adsp = power / 'PianoPower'
drivers = runpy.run_path(str(repo / 'tools/build-support/drivers.py'))
subprocess.run([sys.executable, local/'audio/board-header.py', repo/'boards/erhai/board.toml', work/'ErhaiAudioBoard.h'], check=True)
subprocess.run([sys.executable, local/'audio-input/board-header.py', repo/'boards/erhai/board.toml', work/'ErhaiMicBoard.h'], check=True)
deps = [work, power/'include', drivers['INCLUDE']]
targets = sys.argv[1:] or ['ErhaiAdsp', 'ErhaiAudio']
if 'ErhaiAdsp' in targets:
    sources = ['PianoAdsp.cpp', 'PianoAdspFirmware.c', 'FatVolume.c', 'QcomGlink.c', 'QcomMdt.c', 'QcomQmp.c',
               'QcomRpmh.c', 'QcomSmem.c', 'QcomSmp2p.c', 'Sm8750Scm.c', 'PianoQrtr.c', 'QcomQrtr.c', 'QrtrPorts.c']
    drivers['compile_driver']('ErhaiAdsp', [local/'adsp/ErhaiAdsp.cpp', *(adsp/n for n in sources)],
                              [adsp, *deps], descriptor=local/'adsp/ErhaiAdsp.json')
if 'ErhaiAudio' in targets:
    subprocess.run([sys.executable, local/'audio/aw-profile.py', work/'AwProfile.h'], check=True)
    drivers['compile_driver']('ErhaiAudio', [*sorted((local/'audio').glob('*.cpp')), *sorted((local/'audio-input').glob('*.cpp')),
                              *(audio/n for n in ('PianoGpr.c','PianoAudioReach.c','AudioSequence.c'))],
                              [local/'audio', local/'audio-input', audio, power/'PianoWifi', *deps, adsp], descriptor=local/'audio/ErhaiAudio.json')
