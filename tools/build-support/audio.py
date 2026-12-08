#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Stage the Qualcomm audio processor and the board playback transport."""
import ast
import hashlib
import json
import re
import runpy
import shutil
import subprocess
import sys
import tempfile
import tomllib
from pathlib import Path

PROJECT = Path(__file__).resolve().parents[2]
AUDIO = PROJECT / 'drivers/soc/audio'
ADSP = PROJECT / 'drivers/soc/adsp'
CAPTURE = PROJECT / 'drivers/soc/audio-input'
LOCK = PROJECT / 'pins/audio.lock.toml'
PATCHES = [ADSP/'erhai-adsp.patch', AUDIO/'erhai-audioreach.patch']
KERNEL_BUILD_KEYS = ('builder', 'container', 'cltools', 'kdk', 'sdk', 'mac_sdk',
                     'display_reference', 'desktop_collection', 'mac17j_segments')
DRIVER_GROUP_FUNCTIONS = {
    'display-abi': ('display_abi',),
    'gpu': ('graphics', 'compile_graphics'),
    'backlight': ('backlight',),
    'usb': ('usb_driver', 'usb_host'),
    'storage': ('storage_group', 'platform_standin', 'storage_driver', 'null_ethernet', 'software_aes'),
    'input': ('input_driver',),
    'policy': ('policy_driver',),
    'bluetooth': ('bluetooth_driver',),
    'video': ('video_driver',),
    'sensors': ('sensors_driver',),
    'touch': ('touch_driver',),
    'thermal': ('thermal_driver',),
    'torch': ('extra_driver',),
    'dp': ('extra_driver',),
    'camera': ('extra_driver',),
    'wifi': (),
    'audio': (),
    'power': (),
    'keyboard': (),
}
ALL_SCOPED_FUNCTIONS = {fn for fns in DRIVER_GROUP_FUNCTIONS.values() for fn in fns} | {'run_group'}


def drivers_py_digest(group=None, drivers_path=None):
    """Hash tools/build-support/drivers.py with DRIVER_SPECS and per-group recipes scoped to group."""
    drivers_path = drivers_path or (PROJECT / 'tools/build-support/drivers.py')
    raw = drivers_path.read_text(encoding='utf-8')
    if group is None:
        return hashlib.sha256(raw.encode('utf-8')).digest()
    tree = ast.parse(raw)
    specs = {}
    fn_sources = {}
    common_nodes = []
    for node in tree.body:
        if (isinstance(node, ast.Assign) and len(node.targets) == 1
                and isinstance(node.targets[0], ast.Name) and node.targets[0].id == 'DRIVER_SPECS'):
            specs = ast.literal_eval(node.value)
        elif isinstance(node, ast.FunctionDef) and node.name in ALL_SCOPED_FUNCTIONS:
            fn_sources[node.name] = ast.unparse(node)
        elif isinstance(node, ast.If) and ast.unparse(node.test) == "__name__ == '__main__'":
            continue
        else:
            common_nodes.append(ast.unparse(node))
    state = hashlib.sha256('\n'.join(common_nodes).encode('utf-8') + b'\0')
    state.update(json.dumps(specs.get(group), sort_keys=True).encode('utf-8') + b'\0')
    for fn in DRIVER_GROUP_FUNCTIONS.get(group, ()):
        state.update(fn.encode('utf-8') + b'\0' + fn_sources.get(fn, '').encode('utf-8') + b'\0')
    return state.digest()


def is_kernel_abi_patch(patch_path):
    """True unless patch_path touches exclusively implementation-only (.c/.cc/.cpp/.s/.S) files under bsd/."""
    targets = []
    for line in patch_path.read_text(encoding='utf-8', errors='replace').splitlines():
        if line.startswith(('+++ ', '--- ')):
            tok = line[4:].split('\t')[0].strip()
            if tok != '/dev/null':
                targets.append(re.sub(r'^[ab]/', '', tok))
        elif (m := re.match(r'diff --git a/(\S+) b/(\S+)', line)):
            for side in (m[1], m[2]):
                if side != '/dev/null':
                    targets.append(side)
    if not targets:
        return True
    for target in targets:
        suf = Path(target).suffix
        if suf in ('.h', '.hpp', '.defs', '.iig', '.modulemap'):
            return True
        if target.startswith(('osfmk/', 'pexpert/', 'iokit/', 'EXTERNAL_HEADERS/', 'libkern/')):
            return True
        if not (target.startswith('bsd/') and suf in ('.c', '.cc', '.cpp', '.s', '.S')):
            return True
    return False


def hash_kernel_abi_patches(digest, project=None):
    """Hash XNU patches that can affect exported headers or kext ABI, skipping .c-only bsd/ patches."""
    project = project or PROJECT
    root = project / 'kernel/patches/xnu-12377.121.6'
    abi_patches = {p.relative_to(root).as_posix(): p
                   for p in sorted(root.rglob('*.patch')) if is_kernel_abi_patch(p)}
    series_abi = [e for line in (root / 'series').read_text(encoding='utf-8').splitlines()
                  if (e := line.strip()) and not e.startswith('#') and e in abi_patches]
    digest.update(b'series-abi\0' + '\n'.join(series_abi).encode('utf-8') + b'\0')
    pc = runpy.run_path(str(project / 'tools/build-support/product_cache.py'))
    pc['hash_paths'](digest, project, [abi_patches[k] for k in sorted(abi_patches)])


def compiler_inputs(group=None):
    # Every native kext compiles against the XNU kernel ABI/recipes, the pinned native glue,
    # the macOS/iOS SDK headers, the display reference ABI, and shared driver headers.
    pin = tomllib.loads((PROJECT / 'pins/kernel-build.lock.toml').read_text())
    meta = {k: pin[k] for k in KERNEL_BUILD_KEYS}
    digest = hashlib.sha256(json.dumps(meta, sort_keys=True).encode())
    paths = [
        PROJECT / 'pins/kernel.lock.toml',
        PROJECT / 'tools/build-support/kernel.py',
        PROJECT / 'tools/build-support/kdk-headers.py',
        PROJECT / 'tools/build-support/openstep_parser-2.0.3-py3-none-any.whl',
        PROJECT / 'tools/xnu-tree',
        *sorted((PROJECT / 'drivers/common/smmu').glob('*.h')),
        PROJECT / 'drivers/common/network/include',
    ]
    pc = runpy.run_path(str(PROJECT / 'tools/build-support/product_cache.py'))
    pc['hash_paths'](digest, PROJECT, paths)
    digest.update(b'drivers.py\0' + drivers_py_digest(group) + b'\0')
    hash_kernel_abi_patches(digest, PROJECT)
    return digest.digest()


def version():
    board = tomllib.loads((PROJECT/'boards/erhai/board.toml').read_text())
    digest = hashlib.sha256(repr((board['audio'], board['adsp'])).encode())
    digest.update(compiler_inputs('audio'))
    files = [LOCK, Path(__file__), PROJECT/'firmware/vendor/erhai/audio/aw88261_acf.bin']
    for folder in (AUDIO, ADSP, CAPTURE, PROJECT/'drivers/soc/audio-output'):
        files.extend(sorted(p for p in folder.rglob('*') if p.is_file() and p.suffix in ('.cpp', '.c', '.h', '.py', '.json', '.patch', '.toml')))
    for path in files:
        digest.update(path.read_bytes())
    return digest.hexdigest()


def stage(output, inputs, checkout):
    pin = tomllib.loads(LOCK.read_text())['source']
    wifi_pin = tomllib.loads((PROJECT/'pins/wifi.lock.toml').read_text())['source']
    shared = pin == wifi_pin
    tree = output / ('wifi-upstream' if shared else 'audio-upstream')
    checkout('wifi' if shared else 'audio', pin, inputs, tree)
    work = output / 'audio'
    work.mkdir(exist_ok=True)
    dest = work/'source'
    with tempfile.TemporaryDirectory(dir=work) as temp:
        root = Path(temp)/'source'
        root.mkdir()
        paths = ['package/PianoPower','package/PianoAudio','package/include',
                 'package/PianoWifi/WifiSmmuWindow.h','package/PianoWifi/WifiHw.h']
        with subprocess.Popen(['git','-C',tree,'archive',pin['commit'],*paths],stdout=subprocess.PIPE) as git:
            subprocess.run(['tar','-xf','-','-C',root],stdin=git.stdout,check=True)
            if git.wait():
                raise RuntimeError('Cannot export pinned audio driver sources')
        for patch in PATCHES:
            subprocess.run(['patch','--batch','--fuzz=0','-p1','-i',patch],cwd=root,check=True)
        if dest.exists():
            shutil.rmtree(dest)
        root.rename(dest)
