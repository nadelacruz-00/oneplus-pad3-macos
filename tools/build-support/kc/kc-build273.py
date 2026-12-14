#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""macOS 27.3 kernel collection linker entrypoint (wraps sibling kc-build.py)."""
import importlib.util
import json
import os
from pathlib import Path
import runpy
import sys

HERE = Path(__file__).resolve().parent
SUPPORT = HERE.parent
REPO = SUPPORT.parent.parent


def load_kc_build():
    sys.path.insert(0, str(HERE))
    spec = importlib.util.spec_from_file_location('kc_build', HERE / 'kc-build.py')
    module = importlib.util.module_from_spec(spec)
    sys.modules['kc_build'] = module
    spec.loader.exec_module(module)
    return module


def amfi_page_shift_slot(path, fileset_kc):
    kc = fileset_kc.Kernelcache(Path(path).read_bytes())
    old = kc.macho('com.apple.kernel')
    shift_const = {value for name, kind, sect, desc, value in kc.symbols(old) if name == '_PAGE_SHIFT_CONST'}
    amfi = [(s['va'], s['va'] + s['size']) for s in kc.macho('com.apple.driver.AppleMobileFileIntegrity')['segments']
            if s['size'] and s['name'] != '__LINKEDIT']
    sites = [site for site, value, target, *_ in kc.chained_sites() if target in shift_const and any(a <= site < b for a, b in amfi)]
    if len(sites) != 1:
        raise SystemExit(f'AMFI has {len(sites)} pointers to _PAGE_SHIFT_CONST, expected one')
    print(f'AMFI _PAGE_SHIFT_CONST slot {sites[0]:#x} -> _k27_amfi_page_shift')
    return sites[0]


def main():
    argv = list(sys.argv[1:])
    copyrights_path = None
    if '--copyrights' in argv:
        idx = argv.index('--copyrights')
        copyrights_path = Path(argv[idx + 1])
        del argv[idx:idx + 2]
    sys.argv = [sys.argv[0], *argv]

    module = load_kc_build()
    layout = json.loads(Path(os.environ['KC_SEGADDRS_JSON']).read_text())
    module.DATA_CONST_START = layout['DATA_CONST_START']
    module.DATA_START = layout['DATA_START']

    positional = [a for a in argv if not a.startswith('-')]
    base_kc, output = positional[0], Path(positional[2])
    collection_mod = runpy.run_path(str(SUPPORT / 'collection.py'))
    module.KEPT_POINTER_REBINDS = [
        (amfi_page_shift_slot(base_kc, module.fileset_kc), '_k27_amfi_page_shift'),
        *collection_mod['extra_rebinds'](base_kc, module.fileset_kc),
    ]

    if copyrights_path is not None:
        copyrights = json.loads(copyrights_path.read_text())
        identity_mod = runpy.run_path(str(REPO / 'tools/project_identity.py'))

        def prelink_hook(entries):
            identity_mod['kext_entries'](entries, copyrights)
            collection_mod['cover_personality'](entries)

        module.PRELINK_INFO_HOOK = prelink_hook

    natives = {}
    orig_link = module.kc_native.link

    def recording_link(*args, **kwargs):
        linked = orig_link(*args, **kwargs)
        natives.update(linked['symbols'])
        return linked

    module.kc_native.link = recording_link
    module.main()
    output.with_suffix('.natives.json').write_text(json.dumps(natives))


if __name__ == '__main__':
    main()
