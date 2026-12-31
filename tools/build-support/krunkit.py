#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Build krunkit, which starts a virtual machine, with libkrun on the Gunyah hypervisor and the UEFI firmware its guests start with."""
import hashlib
import json
import os
from pathlib import Path
import runpy
import shutil
import subprocess
import tempfile
import tomllib

PROJECT = Path(__file__).resolve().parents[2]
VIRT = PROJECT / 'userland/virt'
PROGRAM, LIBRARY, FIRMWARE = ('usr/local/bin/krunkit', 'usr/local/lib/libkrun.1.dylib',
                              'usr/local/share/krunkit/KRUN_EFI.silent.fd')
TARGETS = ('aarch64-apple-darwin', 'x86_64-unknown-linux-gnu')  # of the programs, and of the compiler and the crates' build scripts
# Submodules that edk2's packages list as include directories. The build insists on the directories; the firmware uses none of them.
EDK2_UNUSED = ('CryptoPkg/Library/OpensslLib/openssl/include', 'MdeModulePkg/Library/BrotliCustomDecompressLib/brotli/c/include',
               'MdePkg/Library/MipiSysTLib/mipisyst/library/include')
BUILD_FIRMWARE = '''
export WORKSPACE=$PWD EDK_TOOLS_PATH=$PWD/BaseTools GCC5_AARCH64_PREFIX=aarch64-linux-gnu- PYTHON_COMMAND=python3 PYTHONWARNINGS=ignore
export PATH=$EDK_TOOLS_PATH/Source/C/bin:$EDK_TOOLS_PATH/BinWrappers/PosixLike:$PATH
make -s -j"$JOBS" -C "$EDK_TOOLS_PATH/Source/C" GenFw GenFv GenSec GenFfs LzmaCompress GenCrc32 VfrCompile
for f in tools_def build_rule target; do cp "$EDK_TOOLS_PATH/Conf/$f.template" "Conf/$f.txt"; done
build -q -n "$JOBS" -a AARCH64 -t GCC5 -b RELEASE -p ArmVirtPkg/ArmVirtKrun.dsc -D FIRMWARE_VER=krun-gunyah
'''


def install_entries(directory):
    return [(directory / PROGRAM, 0o755), (directory / LIBRARY, 0o755), (directory / FIRMWARE, 0o644)]


def version():
    """Content key covering every source, patch, pin and tool that builds the three files."""
    pin = tomllib.loads((PROJECT / 'pins/kernel-build.lock.toml').read_text())
    state = hashlib.sha256(json.dumps([pin['container'], pin['mac_sdk']], sort_keys=True).encode())
    pc = runpy.run_path(str(PROJECT / 'tools/build-support/product_cache.py'))
    return pc['hash_paths'](state, PROJECT, [PROJECT / 'pins/krunkit.lock.toml', PROJECT / 'tools/build-support/krunkit.py',
                                             VIRT / 'gunyah/Cargo.toml', VIRT / 'gunyah/src', VIRT / 'patches']).hexdigest()


def prepare(work, inputs, build):
    """What the compilers read, which run without a network: the patched sources, their crates and the Rust toolchain."""
    pins = tomllib.loads((PROJECT / 'pins/krunkit.lock.toml').read_text())
    for name in ('krunkit', 'libkrun', 'edk2'):
        build['checkout'](name, pins[name], inputs, work / name, objects_only=True)
        git = ['git', '-C', work / name]
        subprocess.run([*git, 'checkout', '-q', '--force', '--detach', pins[name]['commit']], check=True)
        if patches := sorted((VIRT / 'patches' / name).glob('*.patch')):
            subprocess.run([*git, 'apply', '--index', *patches], check=True)
    for path in EDK2_UNUSED:
        (work / 'edk2' / path).mkdir(parents=True, exist_ok=True)
    # A copy, as new as the patched files: cargo goes by the time of a file, not by what is in it.
    library = work / 'libkrun/src/gunyah'
    shutil.rmtree(library, ignore_errors=True)
    shutil.copytree(VIRT / 'gunyah', library, copy_function=shutil.copyfile)

    rust, wanted = work / 'rust', json.dumps(pins['rust'])
    stamp = rust / '.pins'
    if not stamp.is_file() or stamp.read_text() != wanted:
        unpack = runpy.run_path(str(PROJECT / 'tools/installer-build'))['rust_archive']
        shutil.rmtree(rust, ignore_errors=True)
        for pin in pins['rust']:
            with tempfile.TemporaryDirectory(dir=work) as directory:
                archive = Path(directory) / pin['filename']
                build['stage_file'](pin, inputs, archive)
                unpack(archive, rust)
        stamp.write_text(wanted)

    # Away from the caller's own cargo configuration, which may name a mirror the compiler's container does not know.
    env = dict(os.environ, PATH=f'{rust}/bin:{os.environ["PATH"]}', CARGO_HOME=str(work / 'cargo'))
    for name in ('libkrun', 'krunkit'):
        subprocess.run(['cargo', 'fetch', '-q', '--locked', *('--target=' + target for target in TARGETS), '--manifest-path',
                        work / name / 'Cargo.toml'], cwd='/', env=env, check=True)


def _container_compile():
    work, sdk, target = Path('/build/krunkit'), os.environ['MACOS_SDK'], TARGETS[0]
    subprocess.run(['bash', '-euc', BUILD_FIRMWARE], cwd=work / 'edk2', check=True)
    firmware = work / 'edk2/Build/ArmVirtKrun-AARCH64/RELEASE_GCC5/FV/KRUN_EFI.fd'

    # clang gives a linker of this version the platform and the SDK.
    link = ['-target', 'arm64-apple-macos', '-mlinker-version=957', '-fuse-ld=/opt/apple-toolchain/bin/aarch64-apple-darwin-ld']
    env = dict(os.environ, PATH=f'{work}/rust/bin:{os.environ["PATH"]}', SDKROOT=sdk, MACOSX_DEPLOYMENT_TARGET='26.0',
               CARGO_HOME=str(work / 'cargo'), CARGO_TARGET_DIR=str(work / 'target'),
               CARGO_TARGET_AARCH64_APPLE_DARWIN_LINKER='/usr/lib/llvm-21/bin/clang',
               CARGO_TARGET_AARCH64_APPLE_DARWIN_RUSTFLAGS=' '.join([f'-Lnative={work}/lib', *('-Clink-arg=' + arg for arg in link)]))

    def cargo(name, *features):
        subprocess.run(['cargo', 'build', '--offline', '--locked', '--release', '--target', target, '--jobs', os.environ['JOBS'],
                        '--manifest-path', work / name / 'Cargo.toml', '-p', name, *features], env=env, check=True)
        return work / 'target' / target / 'release'

    root, linked = work / 'install', work / 'lib/libkrun.dylib'
    program, library = root / PROGRAM, root / LIBRARY
    for path in (program, library, root / FIRMWARE, linked):
        path.parent.mkdir(parents=True, exist_ok=True)
    # libkrun's own init is for guests without a firmware.
    shutil.copyfile(cargo('libkrun', '--no-default-features', '--features', 'gunyah') / 'libkrun.dylib', library)
    # Before krunkit is linked, which takes the library's name for the path to load it from.
    subprocess.run(['llvm-install-name-tool', '-id', '/' + LIBRARY, library], check=True)
    shutil.copyfile(library, linked)
    shutil.copyfile(cargo('krunkit') / 'krunkit', program)
    shutil.copyfile(firmware, root / FIRMWARE)

    sign = ['rcodesign', 'sign', '--config-file', '/dev/null', '--binary-identifier']
    subprocess.run([*sign, 'libkrun', library], check=True)
    subprocess.run([*sign, 'krunkit', '--entitlements-xml-file', work / 'krunkit/krunkit.entitlements', program], check=True)
    for path, mode in install_entries(root):
        path.chmod(mode)
    for path in (program, library):
        loaded = [line.split()[0] for line in subprocess.check_output(['llvm-otool', '-L', path], text=True).splitlines()[1:]]
        if [name for name in loaded if not name.startswith(('/usr/lib/', '/System/Library/'))] != ['/' + LIBRARY]:
            raise ValueError(f'{path.name} loads libraries the system does not have: {loaded}')


def artifacts(output, inputs, build):
    work = output / 'krunkit'
    work.mkdir(parents=True, exist_ok=True)
    root, stamp, key = work / 'install', work / '.version', version()
    if stamp.is_file() and stamp.read_text() == key and all(path.is_file() for path, _ in install_entries(root)):
        return root
    stamp.unlink(missing_ok=True)
    shutil.rmtree(root, ignore_errors=True)
    pc = runpy.run_path(str(PROJECT / 'tools/build-support/product_cache.py'))
    cache_root = pc['resolve'](inputs)
    if pc['restore_tree'](cache_root, 'krunkit', key, [('install', root)]) is None:
        prepare(work, inputs, build)
        build['graphics_compile'](output, inputs, 'krunkit.py', build['container_image'](inputs, output))
        pc['store_tree'](cache_root, 'krunkit', key, [('install', root)])
    stamp.write_text(key)
    return root


if __name__ == '__main__':
    _container_compile()
