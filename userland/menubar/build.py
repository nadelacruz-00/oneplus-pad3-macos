#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Cross-compile, sign and stage the ErhaiStatus menu bar app and LaunchAgent."""
import os
from pathlib import Path
import plistlib
import shutil
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools'))
from project_identity import bundle

APP_CONFIG = {'copyright': ''}
SOURCES = ('SystemMetrics', 'BootSwitch', 'UpdateChecker', 'MenuBarRenderer', 'StatusPopoverView', 'main')


def build(work):
    source = Path(__file__).resolve().parent
    work = Path(work).resolve()
    work.mkdir(parents=True, exist_ok=True)
    sdk, cc, ld, signer = (os.environ[k] for k in ('SDK', 'CC', 'LD', 'SIGNER'))
    flags = ['-target', 'arm64e-apple-macos14.0', '-isysroot', sdk,
             '-Wall', '-Wextra', '-Werror', '-O2', '-fobjc-arc', '-fblocks',
             '-I', str(source)]
    objects = []
    for name in SOURCES:
        obj = work / f'menubar-{name}.o'
        subprocess.run([cc, *flags, '-c', str(source / f'{name}.m'), '-o', str(obj)], check=True)
        objects.append(str(obj))

    root = work / 'install'
    contents = root / 'Applications/ErhaiStatus.app/Contents'
    macos = contents / 'MacOS'
    resources = contents / 'Resources'
    macos.mkdir(parents=True, exist_ok=True)
    binary = macos / 'ErhaiStatus'

    info = {
        'CFBundleIdentifier': 'org.erhai.status',
        'CFBundleExecutable': 'ErhaiStatus',
        'CFBundleName': 'ErhaiStatus',
        'CFBundlePackageType': 'APPL',
        'CFBundleIconFile': 'AppIcon',
        'CFBundleDevelopmentRegion': 'en',
        'CFBundleLocalizations': ['en', 'zh-Hans'],
        'LSMinimumSystemVersion': '14.0',
        'LSUIElement': True,
        'NSHighResolutionCapable': True,
        'NSAppleEventsUsageDescription': 'Restart the tablet into Ubuntu or Android through loginwindow.',
    }
    bundle(info, APP_CONFIG)
    (contents / 'Info.plist').write_bytes(plistlib.dumps(info))

    resources.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(source / 'AppIcon.icns', resources / 'AppIcon.icns')
    (resources / 'AppIcon.icns').chmod(0o644)

    for lang in ('en', 'zh-Hans'):
        lproj = resources / f'{lang}.lproj'
        lproj.mkdir(parents=True, exist_ok=True)
        dst = lproj / 'Localizable.strings'
        shutil.copyfile(source / f'{lang}.lproj/Localizable.strings', dst)
        dst.chmod(0o644)

    subprocess.run([
        ld, '-arch', 'arm64e', '-platform_version', 'macos', '14.0', '26.1',
        '-syslibroot', sdk, '-o', str(binary), *objects,
        '-framework', 'AppKit', '-framework', 'Foundation', '-framework', 'CoreFoundation',
        '-framework', 'CoreGraphics', '-framework', 'QuartzCore',
        '-framework', 'CoreServices', '-framework', 'ApplicationServices', '-framework', 'IOKit',
        '-lobjc', '-lSystem',
    ], check=True)
    subprocess.run([
        signer, 'sign', '--config-file', '/dev/null', '--binary-identifier', 'org.erhai.status',
        str(binary),
    ], check=True)
    binary.chmod(0o755)

    launch = root / 'Library/LaunchAgents/org.erhai.status.plist'
    launch.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(source / launch.name, launch)
    launch.chmod(0o644)


if __name__ == '__main__':
    build(Path(sys.argv[1]))
