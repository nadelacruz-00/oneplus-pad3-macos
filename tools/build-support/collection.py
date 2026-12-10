#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Link the board's native objects in provider order and verify the resulting fileset."""
import json
import os
from pathlib import Path
import plistlib
import runpy
import subprocess
import sys
import tempfile
import tomllib

WORK = Path.cwd()
INPUTS = Path('/build/driver-inputs')
OBJECTS = Path('/build/native-kexts')
KEEP = Path('/project/kernel/config/desktop-kc-keep.txt')
MODULES = ('ARMPlatformStandIn', 'NativeUfs', 'NativeRamBlock', 'NativeGopDisplay', 'PianoNullEthernet',
           'SoftwareAES', 'ErhaiBootMailbox', 'ErhaiTouch', 'PianoA830', 'Sm8750Video', 'PianoDpu', 'PianoInput',
           'Sm8750Thermal', 'PianoPolicy', 'PianoDwc3', 'PianoWifi', 'PianoWifiEthernet', 'Sm8750Bluetooth',
           'ErhaiAdsp', 'ErhaiAudio', 'ErhaiAudioOutput', 'ErhaiPower', 'ErhaiPump', 'ErhaiBacklight',
           'ErhaiKeyboard', 'PianoSensors', 'PianoUsbHost', 'PianoUsbHostStackA2', 'PianoXhciHost', 'Sm8750Torch',
           'Sm8750Dp', 'Sm8750Camera')


TOPCASE = 'com.apple.driver.AppleTopCaseDriverV2'
MT_DRIVER = 'com.apple.driver.AppleTopCaseHIDEventDriver'
MT_RULE = 'Magic Trackpad USB macOS Event Driver - TopCase - 613'
COVER_RULE = 'Erhai cover multitouch'

SANDBOX = 'com.apple.security.sandbox'
SANDBOX_SYSCTLBYNAME = '_k27_sandbox_sysctlbyname'


def _defined_kernel_symbols(kc, names):
    old = kc.macho('com.apple.kernel')
    return {value for name, kind, sect, desc, value in kc.symbols(old)
            if name in names and (kind & 0x0e) == 0x0e and not (kind & 0xe0)}


def _bundle_ranges(kc, bundle):
    return [(s['va'], s['va'] + s['size']) for s in kc.macho(bundle)['segments']
            if s['size'] and s['name'] != '__LINKEDIT']


def _in_ranges(va, ranges):
    return any(low <= va < high for low, high in ranges)


def sandbox_sysctlbyname_slot(kc):
    """Locate com.apple.security.sandbox's sole chained pointer to _sysctlbyname."""
    targets = _defined_kernel_symbols(kc, {'_sysctlbyname', '_kernel_sysctlbyname'})
    if not targets:
        raise ValueError('com.apple.kernel does not define _sysctlbyname')
    sandbox = _bundle_ranges(kc, SANDBOX)
    sites = [site for site, value, target, *_ in kc.chained_sites()
             if target in targets and _in_ranges(site, sandbox)]
    if len(sites) != 1:
        raise ValueError(f'{SANDBOX} has {len(sites)} pointers to _sysctlbyname, expected one')
    print(f'Sandbox _sysctlbyname slot {sites[0]:#x} -> {SANDBOX_SYSCTLBYNAME}')
    return sites[0]


def extra_rebinds(path, fileset_kc):
    kc = fileset_kc.Kernelcache(Path(path).read_bytes())
    return [(sandbox_sysctlbyname_slot(kc), SANDBOX_SYSCTLBYNAME)]


def cover_personality(entries):
    # Inherit parser and preference defaults from the pinned donor at build time.
    # Only the UART cover has a mechanical switch without force or an actuator.
    entry = next(e for e in entries if e['CFBundleIdentifier'] == TOPCASE)
    rules = entry['IOKitPersonalities']
    stock = rules[MT_RULE]
    rules[COVER_RULE] = dict(stock,
        IOParentMatch={'IOProviderClass': 'ErhaiCoverHID'},
        IOProbeScore=stock.get('IOProbeScore', 0) + 1,
        DefaultMultitouchProperties=dict(stock['DefaultMultitouchProperties'],
                                         ForceSupported=False, ActuationSupported=False))


def check_trackpad(bundles, executables):
    by_id = {b['CFBundleIdentifier']: b for b in bundles}
    rules = by_id[TOPCASE]['IOKitPersonalities']
    for name in (MT_RULE, COVER_RULE):
        rule = rules[name]
        if (rule['CFBundleIdentifier'] != MT_DRIVER or MT_DRIVER not in executables
                or rule['IOClass'] != 'AppleMultitouchTrackpadHIDEventDriver'
                or rule['IOProviderClass'] != 'IOHIDInterface' or rule['VendorID'] != 0x05ac
                # The pinned 613 rule omits Transport. If specified it must
                # accept ErhaiCoverHID::newTransportString's USB profile.
                or rule.get('Transport', 'USB') != 'USB'
                or 613 not in rule['ProductIDArray']
                or {'DeviceUsage': 2, 'DeviceUsagePage': 1} not in rule['DeviceUsagePairs']):
            raise ValueError(f'Invalid trackpad binding: {name}')
    stock = rules[MT_RULE]
    stock_defaults = stock['DefaultMultitouchProperties']
    if ('IOParentMatch' in stock or stock_defaults.get('ForceSupported') is not True
            or stock_defaults.get('ActuationSupported') is not True):
        raise ValueError('Modified stock 613 trackpad capabilities')
    cover = rules[COVER_RULE]
    defaults = cover['DefaultMultitouchProperties']
    if (cover['IOParentMatch'] != {'IOProviderClass': 'ErhaiCoverHID'}
            or cover['IOProbeScore'] <= rules[MT_RULE].get('IOProbeScore', 0)
            or defaults['ForceSupported'] is not False or defaults['ActuationSupported'] is not False):
        raise ValueError('Invalid cover-specific trackpad capabilities')
    print(f'{MT_RULE} and {COVER_RULE} backed by {MT_DRIVER} fileset entry')


def readback(path, expected, codeless):
    sys.path.insert(0, str(WORK / 'scripts'))
    from fileset_kc import Kernelcache
    collection = Kernelcache(path.read_bytes())
    info = next(s for s in collection.segments if s['name'] == '__PRELINK_INFO')['sections'][0]
    start = info['fileoff']
    plist = plistlib.loads(collection.data[start:start + info['size']].rstrip(b'\0'))
    bundles = plist['_PrelinkInfoDictionary']
    check_trackpad(bundles, collection.entries)
    names = {b['CFBundleIdentifier'] for b in bundles}
    for b in bundles:
        missing = set(b.get('OSBundleLibraries', {})) - names
        if missing:
            raise ValueError(f'{b["CFBundleIdentifier"]}: missing libraries {missing}')
    if (set(KEEP.read_text().split()) | codeless) - names or expected - set(collection.entries):
        raise ValueError('Requested bundle missing from the kernel collection')
    segments = sorted((s['va'], s['va'] + s['size'], bundle, s['name']) for bundle in collection.entries
                      for s in collection.macho(bundle)['segments'] if s['size'] and s['name'] != '__LINKEDIT')
    for left, right in zip(segments, segments[1:]):
        if left[1] > right[0]:
            raise ValueError(f'Overlapping segments {left} and {right}')
    print(f'{len(collection.entries)} entries and {len(segments)} private segments; all requested bundles present')


def load_copyrights(specs, driver_root):
    # Local descriptors own bundle attribution, including imported drivers whose
    # code and link descriptors come from upstream. The upstream paths of a tree
    # imported with an ORIGIN.toml hold upstream's descriptors, not local ones.
    upstream = [origin.parent / path.removeprefix('package/') for origin in driver_root.rglob('ORIGIN.toml')
                for path in tomllib.loads(origin.read_text())['paths']]
    metadata = {}
    for path in driver_root.rglob('*.json'):
        if any(path.is_relative_to(directory) for directory in upstream):
            continue
        descriptor = json.loads(path.read_text())
        if 'bundle' in descriptor:
            metadata[descriptor['bundle']] = descriptor
    copyrights = {}
    for path in specs:
        identifier = json.loads(path.read_text())['bundle']
        try:
            authors = metadata[identifier]['copyright']
        except KeyError:
            raise ValueError(f'{identifier}: missing copyright in local driver descriptor') from None
        if not isinstance(authors, str):
            raise ValueError(f'{identifier}: copyright must be a string')
        copyrights[identifier] = {'copyright': authors}
    return copyrights


def verify_bluetooth_stack(path, bluetooth, standin):
    """Verify the linked Bluetooth family, singleton gating, and inert hardware personalities."""
    sys.path.insert(0, str(WORK / 'scripts'))
    from fileset_kc import Kernelcache
    collection = Kernelcache(path.read_bytes())
    info = next(s for s in collection.segments if s['name'] == '__PRELINK_INFO')['sections'][0]
    start = info['fileoff']
    entries = {row['CFBundleIdentifier']: row for row in plistlib.loads(collection.data[start:start + info['size']].rstrip(b'\0'))['_PrelinkInfoDictionary']}
    executables = set(collection.entries)
    problems = []
    for bundle_id, entry in entries.items():
        absent = sorted(set(entry.get('OSBundleLibraries', {})) - set(entries))
        if absent:
            problems.append(f'{bundle_id}: unresolved library metadata {", ".join(absent)}')
    usb_profile = any(b in entries for b in ('com.unixnu.driver.PianoUsbHostStack', 'com.unixnu.driver.PianoUsbHostStackA2'))
    if standin['bundle'] not in executables:
        problems.append('native platform stand-in executable absent')
    for bundle_id in standin.get('stands_in_for', ()):
        if bundle_id in entries:
            problems.append(f'{bundle_id}: Apple-only hardware implementation was retained')
    for bundle_id, patches in bluetooth['patch_personalities'].items():
        if usb_profile and bundle_id != 'com.apple.iokit.IOBluetoothFamily':
            continue
        entry = entries.get(bundle_id)
        if entry is None:
            problems.append(f'{bundle_id}: absent from collection')
            continue
        personalities = entry.get('IOKitPersonalities', {})
        for name, props in personalities.items():
            if bundle_id == 'com.apple.iokit.IOBluetoothFamily' and name == 'IOBluetoothHCIController':
                if props.get('IOProviderClass') != 'IOResources' or props.get('IOResourceMatch') != 'Sm8750BluetoothStack':
                    problems.append('Bluetooth singleton is not gated on Sm8750BluetoothStack')
            elif props.get('IOProviderClass') != 'Sm8750BluetoothUnusedHardware':
                problems.append(f'{bundle_id}/{name}: hardware personality remains active')
        if set(personalities) != set(patches):
            problems.append(f'{bundle_id}: personality set differs from reviewed dependency closure')
    if 'com.apple.iokit.IOBluetoothFamily' not in executables:
        problems.append('BluetoothFamily executable absent (a fake personality is insufficient)')
    if problems:
        raise ValueError('\n'.join(problems))
    print('Bluetooth stack: real Family retained, singleton gated, imported hardware personalities inert')


def main():
    native = INPUTS / 'native'
    persistent = sys.argv[1:] == ['--persistent-data']
    suffix = '-persistent' if persistent else ''
    target = Path('/build') / f'kernelcollection{suffix}.bin'
    keep = KEEP.read_text().split()
    specs = [(Path('/build/persistent-kexts') if persistent and name == 'NativeUfs' else OBJECTS) /
             (name + '.json') for name in MODULES]
    copyrights = load_copyrights(specs, Path('/project/drivers'))
    kernel = WORK / 'out/k27/kernel.macho'
    base = INPUTS / 'desktop_collection.bin'
    with tempfile.TemporaryDirectory(dir='/build') as temp:
        staging = Path(temp)
        # Each call gets a clean copy of the pinned builder sources.
        subprocess.run(['git', 'clone', '-q', '--local', WORK, staging / 'builder'], check=True)
        builder = staging / 'builder'
        for group in ('k27-kc', 'k273-kc'):
            for patch in sorted((native / 'patches' / group).glob('*.patch')):
                subprocess.run(['git', '-C', builder, 'apply', patch], check=True)
        (builder / 'configs/kc-keep.txt').write_text(KEEP.read_text())
        normalized = staging / 'desktop_collection.normalized.bin'
        subprocess.run(['python3', native / 'tooling/k27/normalize-bluetooth-codeless.py', base, normalized], check=True)
        # The USB profile gates these two IOResources personalities itself.
        index = MODULES.index('Sm8750Bluetooth')
        bluetooth = json.loads(specs[index].read_text())
        del bluetooth['patch_personalities']['com.apple.iokit.IOUSBHostFamily']
        specs[index] = staging / 'Sm8750Bluetooth.json'
        specs[index].write_text(json.dumps(bluetooth))
        # Stamp every locally linked descriptor, including codeless bundles.
        identity = runpy.run_path('/project/tools/project_identity.py')
        descriptors = [json.loads(path.read_text()) for path in specs]
        identifiers = {spec['bundle'] for spec in descriptors}
        for index, spec in enumerate(descriptors):
            spec['copyright'] = copyrights[spec['bundle']]['copyright']
            spec['version'] = identity['version']()
            for dependency in spec.get('libraries', {}):
                if dependency in identifiers:
                    spec['libraries'][dependency] = identity['version']()
            specs[index] = staging / (spec['name'] + '.json')
            specs[index].write_text(json.dumps(spec))
        # Add attribution before the linker sizes and serializes __PRELINK_INFO.
        linker = builder / 'scripts/kc-build.py'
        source = linker.read_text()
        marker = "    plist['_PrelinkInfoDictionary'] = entries"
        if source.count(marker) != 1:
            raise ValueError('Unsupported KC metadata serializer')
        source = source.replace(marker,
            "    import runpy\n    runpy.run_path('/project/tools/project_identity.py')['kext_entries'](entries, "
            + repr(copyrights) + ")\n"
            "    runpy.run_path('/project/tools/build-support/collection.py')['cover_personality'](entries)\n" + marker)
        linker.write_text(source)
        # Rebind Sandbox's sole _sysctlbyname GOT slot to k27_sandbox_sysctlbyname so
        # Seatbelt evaluates (system-attribute virtual-device) as true without exposing
        # VM state to AMFI, IOCryptoAcceleratorFamily, or userland sysctl.
        driver = builder / 'k27/kc-build273-piano.py'
        driver_source = driver.read_text()
        rebind_marker = ("module.KEPT_POINTER_REBINDS = [(amfi_page_shift_slot("
                         "[a for a in sys.argv[1:] if not a.startswith('-')][0]), '_k27_amfi_page_shift')]")
        if driver_source.count(rebind_marker) != 1:
            raise ValueError('Unsupported KC pointer rebind table')
        driver_source = driver_source.replace(
            rebind_marker,
            rebind_marker + "\nimport runpy as _erhai_runpy\n"
            "module.KEPT_POINTER_REBINDS += _erhai_runpy.run_path('/project/tools/build-support/collection.py')"
            "['extra_rebinds']([a for a in sys.argv[1:] if not a.startswith('-')][0], module.fileset_kc)")
        driver.write_text(driver_source)
        layout = staging / 'segments.json'
        subprocess.run(['python3', builder / 'k27/kc27-layout.py', normalized, kernel,
                        '--natives', OBJECTS], check=True)
        # The layout checker estimates headroom using the current kernel's size.
        # Link the collection at the addresses actually used to link the Mach-O.
        segments = tomllib.loads(Path('/project/pins/kernel-build.lock.toml').read_text())['mac17j_segments']
        layout.write_text(json.dumps(dict(DATA_CONST_START=segments['__DATA_CONST'], DATA_START=segments['__KLDDATA'])))
        candidate = staging / 'collection.bin'
        env = dict(os.environ, KC_NATIVE_PLACEMENT='best-fit', KC_SEGADDRS_JSON=str(layout))
        command = ['python3', builder / 'k27/kc-build273-piano.py', normalized, kernel, candidate, '--keep', *keep,
                   '--native', *specs]
        with (Path('/build') / f'collection{suffix}.log').open('w') as report:
            subprocess.run(command, env=env, check=True, stdout=report, stderr=subprocess.STDOUT)
        for line in (Path('/build') / f'collection{suffix}.log').read_text().splitlines():
            if 'problem slots' in line and not line.endswith(': 0 problem slots'):
                raise ValueError(line)
        compacted = staging / 'collection.compact.bin'
        subprocess.run(['python3', native / 'tooling/k273/compact-kc-linkedit.py', candidate, compacted], check=True)
        compacted.replace(candidate)
        verify_bluetooth_stack(candidate, bluetooth, json.loads((OBJECT_STANDIN := specs[MODULES.index('ARMPlatformStandIn')]).read_text()))
        descriptors = [json.loads(path.read_text()) for path in specs]
        readback(candidate, {s['bundle'] for s in descriptors if 'objects' in s},
                 {s['bundle'] for s in descriptors if 'objects' not in s})
        candidate.with_suffix('.natives.json').replace(target.with_suffix('.natives.json'))
        candidate.replace(target)
    print(target)


if __name__ == '__main__':
    main()
