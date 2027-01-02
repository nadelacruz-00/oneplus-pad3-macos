#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Cross-compile, sign and stage AirPodsMic.driver and erhai-airpods-mic. With --load-test: the plug-in that needs no driver."""
import os
from pathlib import Path
import plistlib
import shutil
import subprocess
import sys

FACTORY = '6C0B7B52-2B0E-4E53-9C39-0C1F0E6B7A11'
PLUGIN_TYPE = '443ABAB8-E7B3-491A-B985-BEB9187030DB'   # kAudioServerPlugInTypeUUID


def build(work, load_test=False):
    source = Path(__file__).resolve().parent
    work = Path(work).resolve()
    work.mkdir(parents=True, exist_ok=True)
    sdk, cc, ld, signer = (os.environ[k] for k in ('SDK', 'CC', 'LD', 'SIGNER'))
    root = work / 'install'

    def binary(name, src, kind, output, flags=()):
        obj = work / f'{name}.o'
        subprocess.run([cc, '-target', 'arm64e-apple-macos14.0', '-isysroot', sdk, '-std=c11', '-D_DARWIN_C_SOURCE', '-Wall', '-Wextra',
                        '-Werror', '-O2', '-fvisibility=hidden', *flags, '-I', source, '-c', source / src, '-o', obj], check=True)
        output.parent.mkdir(parents=True, exist_ok=True)
        subprocess.run([ld, '-arch', 'arm64e', *kind, '-platform_version', 'macos', '14.0', '26.1', '-syslibroot', sdk, '-o', output, obj,
                        *(v for f in ('AudioToolbox', 'CoreAudio', 'CoreFoundation', 'IOKit') for v in ('-framework', f)), '-lSystem'],
                       check=True)
        output.chmod(0o755)

    driver = root / 'Library/Audio/Plug-Ins/HAL/AirPodsMic.driver'
    shutil.rmtree(driver, ignore_errors=True)
    binary('AirPodsMic', 'AirPodsMicPlugIn.c', ['-bundle'], driver / 'Contents/MacOS/AirPodsMic', ['-DMIC_LOAD_TEST'] if load_test else [])
    info = {
        'CFBundleIdentifier': 'org.erhai.airpods-mic', 'CFBundleExecutable': 'AirPodsMic', 'CFBundleName': 'AirPodsMic',
        'CFBundlePackageType': 'BNDL', 'CFBundleInfoDictionaryVersion': '6.0', 'CFBundleShortVersionString': '0.2',
        'CFBundleVersion': '2', 'LSMinimumSystemVersion': '14.0',
        'CFPlugInFactories': {FACTORY: 'AirPodsMicCreate'}, 'CFPlugInTypes': {PLUGIN_TYPE: [FACTORY]},
        'AudioServerPlugIn_IOKitUserClients': ['ErhaiAapMicUserClient'],
    }
    if not load_test:
        info['AudioServerPlugIn_LoadingConditions'] = {'IOService Matching': [{'IOProviderClass': 'ErhaiAapMic'}]}
    (driver / 'Contents/Info.plist').write_bytes(plistlib.dumps(info))
    subprocess.run([signer, 'sign', '--config-file', '/dev/null', driver], check=True)
    tool = root / 'usr/local/bin/erhai-airpods-mic'
    binary('erhai-airpods-mic', 'erhai-airpods-mic.c', [], tool)
    subprocess.run([signer, 'sign', '--config-file', '/dev/null', '--binary-identifier', 'org.erhai.airpods-mic-tool', tool], check=True)


if __name__ == '__main__':
    build(sys.argv[1], '--load-test' in sys.argv[2:])
