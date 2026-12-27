#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Build, sign and stage the application that turns the pen on over Bluetooth."""
import os
from pathlib import Path
import plistlib
import shutil
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools'))
from project_identity import bundle as stamp_bundle

# The image's own programs are the system's to TCC: it asks the user for none of them, so what one may use is in its signature.
ENTITLEMENTS = {'com.apple.private.tcc.allow': ['kTCCServiceBluetoothAlways']}


def build(work):
    source = Path(__file__).resolve().parent
    sdk, cc, ld, signer = (os.environ[k] for k in ('SDK', 'CC', 'LD', 'SIGNER'))
    root = work / 'install'
    app = root / 'Applications/ErhaiPen.app'
    shutil.rmtree(app, ignore_errors=True)
    binary = app / 'Contents/MacOS/ErhaiPen'
    binary.parent.mkdir(parents=True)
    obj = work / 'ErhaiPen.o'
    subprocess.run([cc, '-target', 'arm64e-apple-macos14.0', '-isysroot', sdk, '-Wall', '-Wextra', '-Werror', '-O2',
                    '-fobjc-arc', '-fblocks', '-c', source / 'ErhaiPen.m', '-o', obj], check=True)
    subprocess.run([ld, '-arch', 'arm64e', '-platform_version', 'macos', '14.0', '26.1', '-syslibroot', sdk, '-o', binary, obj,
                    *(v for f in ('AppKit', 'CoreBluetooth', 'CoreFoundation', 'CoreGraphics', 'Foundation', 'IOKit')
                      for v in ('-framework', f)), '-lobjc', '-lSystem'], check=True)
    binary.chmod(0o755)
    info = dict(CFBundleDevelopmentRegion='en', CFBundleDisplayName='Erhai Pen', CFBundleExecutable='ErhaiPen',
                CFBundleIdentifier='org.erhai.pen', CFBundleName='Erhai Pen', CFBundlePackageType='APPL', LSMinimumSystemVersion='14.0',
                LSUIElement=True)
    stamp_bundle(info, {'copyright': ''})
    (app / 'Contents/Info.plist').write_bytes(plistlib.dumps(info))
    entitlements = work / 'ErhaiPen.entitlements.plist'
    entitlements.write_bytes(plistlib.dumps(ENTITLEMENTS))
    subprocess.run([signer, 'sign', '--config-file', '/dev/null', '--entitlements-xml-file', entitlements, app], check=True)
    launch = root / 'Library/LaunchAgents/org.erhai.pen.plist'
    launch.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(source / launch.name, launch)


if __name__ == '__main__':
    build(Path(sys.argv[1]))
