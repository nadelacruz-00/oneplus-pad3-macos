#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Build, sign and stage the VideoToolbox decoder plug-in through which sandboxed clients reach the VPU."""
import os
from pathlib import Path
import plistlib
import runpy
import subprocess
import sys

SOURCE = Path(__file__).resolve().parent
PROJECT = SOURCE.parents[1]
VIDEO = PROJECT / 'drivers/soc/video'
sys.path.insert(0, str(PROJECT / 'tools'))
from project_identity import bundle as stamp_bundle

NAME = 'Sm8750VideoService'
BUNDLE = f'System/Library/Video/Plug-Ins/{NAME}.bundle'
FACTORY = 'Sm8750VideoServiceCreateInstance'
# Below the host's own entries (vtcontract::inventoryEntry), so a client that can open the VPU keeps decoding in process.
RATING = 300


def host_inventory(work):
    """The decoder list Sm8750VideoVTHost.cpp sends, made by the same code: [{'Codec': short name, 'Entry': entry}]."""
    work.mkdir(parents=True, exist_ok=True)
    board = runpy.run_path(str(PROJECT / 'tools/board.py'))
    subprocess.run([sys.executable, VIDEO / 'video-pin.py', board['TOML'],
                    board['PINS'] / 'vendor-firmware.lock.toml', work / 'ErhaiVideoBoard.h'], check=True)
    tool = work / 'video-service-inventory'
    # Without -Wall: the imported video headers do not build warning-free with GCC.
    subprocess.run(['c++', '-std=c++17', '-O1', '-I', work, '-I', VIDEO, '-I', VIDEO / 'vt',
                    SOURCE / 'inventory.cpp', '-o', tool], check=True)
    return plistlib.loads(subprocess.run([tool], check=True, stdout=subprocess.PIPE).stdout)


def info_plist(inventory):
    # Keys as in the stock AppleVideoDecoder.bundle; without VTAllowSandboxedDecode, which VTDecoderXPCService reads as allowed.
    implementations = [{
        'CMClassID': 'com.apple.videotoolbox.videodecoder',
        'CMClassImplementationID': 'org.erhai.sm8750video.service.' + item['Codec'],
        'CMClassImplementationName': item['Entry']['CMClassImplementationName'] + ' service',
        'CMClassImplementationVersion': 1,
        'CMExecutableArchitectures': ['arm64e'],
        'CMFactoryFunction': FACTORY,
        'CMMatchingInfo': {
            'VTCodecType': item['Entry']['VTCodecType'],
            'VTDecoderCapabilities': item['Entry']['VTDecoderCapabilities'],
            'VTIsHardwareAccelerated': True,
            'VTRating': RATING,
        },
    } for item in inventory]
    info = {
        'CFBundleDevelopmentRegion': 'en',
        'CFBundleExecutable': NAME,
        'CFBundleIdentifier': 'org.erhai.sm8750video.service',
        'CFBundleInfoDictionaryVersion': '6.0',
        'CFBundleName': NAME,
        'CFBundlePackageType': 'BNDL',
        'CFBundleSupportedPlatforms': ['MacOSX'],
        'CMClassImplementations': implementations,
        'LSMinimumSystemVersion': '14.0',
    }
    return stamp_bundle(info, {'copyright': ''})


def build(work):
    sdk, cc, ld, signer = (os.environ[k] for k in ('SDK', 'CC', 'LD', 'SIGNER'))
    bundle = work / 'install' / BUNDLE
    (bundle / 'Contents/MacOS').mkdir(parents=True)
    (bundle / 'Contents/Info.plist').write_bytes(plistlib.dumps(info_plist(host_inventory(work / 'video-service'))))
    obj = work / f'{NAME}.o'
    subprocess.run([cc, '-target', 'arm64e-apple-macos14.0', '-isysroot', sdk, '-std=c++17', '-fno-exceptions',
                    '-fno-rtti', '-Wall', '-Wextra', '-Werror', '-O2', '-I', VIDEO / 'vt', '-c', SOURCE / f'{NAME}.cpp',
                    '-o', obj], check=True)
    binary = bundle / 'Contents/MacOS' / NAME
    subprocess.run([ld, '-arch', 'arm64e', '-platform_version', 'macos', '14.0', '26.1', '-syslibroot', sdk, '-bundle',
                    '-o', binary, obj, '-framework', 'VideoToolbox', '-framework', 'CoreFoundation', '-lSystem'], check=True)
    subprocess.run([signer, 'sign', '--config-file', '/dev/null', bundle], check=True)
    binary.chmod(0o755)


if __name__ == '__main__':
    build(Path(sys.argv[1]))
