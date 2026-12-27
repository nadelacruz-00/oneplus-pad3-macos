#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Build, sign and stage the event-driven thermal pressure and Low Power Mode LaunchDaemon."""
import os
from pathlib import Path
import shutil
import subprocess
import sys


def build(work):
    source = Path(__file__).resolve().parent
    obj = work / 'erhai-thermald.o'
    root = work / 'install'
    target = root / 'usr/local/libexec/erhai-thermald'
    target.parent.mkdir(parents=True, exist_ok=True)
    sdk, cc, ld, signer = (os.environ[k] for k in ('SDK', 'CC', 'LD', 'SIGNER'))
    subprocess.run([cc, '-target', 'arm64e-apple-macos14.0', '-isysroot', sdk,
                    '-D_DARWIN_C_SOURCE', '-Wall', '-Wextra', '-Werror', '-O2', '-fobjc-arc', '-fblocks',
                    '-I', source, '-c', source / 'erhai-thermald.m', '-o', obj], check=True)
    subprocess.run([ld, '-arch', 'arm64e', '-platform_version', 'macos', '14.0', '26.1',
                    '-syslibroot', sdk, '-o', target, obj,
                    '-framework', 'Foundation', '-framework', 'CoreFoundation', '-framework', 'IOKit',
                    '-lobjc', '-lSystem'], check=True)
    subprocess.run([signer, 'sign', '--config-file', '/dev/null', '--binary-identifier',
                    'org.erhai.thermald', target], check=True)
    target.chmod(0o755)
    launch = root / 'Library/LaunchDaemons/org.erhai.thermald.plist'
    launch.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(source / launch.name, launch)
    launch.chmod(0o644)


if __name__ == '__main__':
    build(Path(sys.argv[1]))
