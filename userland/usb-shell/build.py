#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Build the development USB shell helper and retain its readiness protocol."""
import os
from pathlib import Path
import shutil
import subprocess
import sys


def build(work):
    here = Path(__file__).resolve().parent
    obj = work / 'sm8750-usb-shell.o'
    root = work / 'install'
    target = root / 'usr/local/libexec/sm8750-usb-shell'
    target.parent.mkdir(parents=True, exist_ok=True)
    sdk, cc, ld, signer = (os.environ[k] for k in ('SDK', 'CC', 'LD', 'SIGNER'))
    subprocess.run([cc, '-target', 'arm64e-apple-macos14.0', '-isysroot', sdk,
                    '-O2', '-c', here / 'sm8750-usb-shell.c', '-o', obj], check=True)
    subprocess.run([ld, '-arch', 'arm64e', '-platform_version', 'macos', '14.0', '26.1',
                    '-syslibroot', sdk, '-o', target, obj, '-lSystem'], check=True)
    subprocess.run([signer, 'sign', '--config-file', '/dev/null', '--binary-identifier',
                    'org.erhai.sm8750-usb-shell', target], check=True)
    target.chmod(0o755)
    launch = root / 'Library/LaunchDaemons/org.erhai.sm8750-usb-shell.plist'
    launch.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(here / 'org.erhai.sm8750-usb-shell.plist', launch)


if __name__ == '__main__':
    build(Path(sys.argv[1]))
