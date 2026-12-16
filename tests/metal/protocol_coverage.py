# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Every required method of the Metal protocols the frontend's classes adopt (the conformances table of
NativeBridgeMetalFrontend.mm, read against the pinned SDK's headers) is implemented, or listed in
protocol-coverage-allowlist.txt with the reason it is answered nil/0. A protocol method the frontend lacks is answered by
NBObject's forwarding as a silent no-op, so a missing one shows up here instead of as a game's blank frames.

  python3 tests/metal/protocol_coverage.py BUILD [--list]
"""
from pathlib import Path
import re
import sys
import tomllib

ROOT = Path(__file__).resolve().parents[2]
FRONTEND = ROOT / 'userland/metal/NativeMetal/NativeBridgeMetalFrontend.mm'
ALLOWLIST = Path(__file__).with_name('protocol-coverage-allowlist.txt')
MACRO_CALL = re.compile(r'\b(API_AVAILABLE|API_UNAVAILABLE|API_DEPRECATED\w*|MTL_\w+|NS_\w+|__attribute__)\s*\((?:[^()]|\([^()]*\))*\)')
WORDS = re.compile(r'\b(NS_RETURNS_RETAINED|NS_REFINED_FOR_SWIFT|MTL_\w+|NS_SWIFT_\w+)\b')
TYPE = r'\((?:[^()]|\([^()]*(?:\([^()]*\))?[^()]*\))*\)'


def uncomment(text):
    return re.sub(r'//[^\n]*', '', re.sub(r'/\*.*?\*/', '', text, flags=re.S))


def selector(declaration):
    text = WORDS.sub('', MACRO_CALL.sub('', declaration)).strip().lstrip('-').strip()
    text = re.sub(r'^' + TYPE, '', text).strip()
    parts = re.findall(r'(\w+)\s*:\s*' + TYPE + r'\s*\w+', text)
    if parts:
        return ''.join(p + ':' for p in parts)
    match = re.match(r'(\w+)', text)
    return match.group(1) if match else None


def unavailable_on_macos(declaration):
    return any('macos' in m.group(0) for m in re.finditer(r'API_UNAVAILABLE\s*\([^)]*\)', declaration))


def protocols(headers):
    text = uncomment('\n'.join(p.read_text(errors='replace') for p in sorted(headers.glob('*.h'))))
    table = {}
    for m in re.finditer(r'@protocol\s+(\w+)\b\s*(<([^>]*)>)?(?!\s*[;,])(.*?)@end', text, re.S):
        parents = [p.strip() for p in (m.group(3) or '').split(',') if p.strip() and p.strip() != 'NSObject']
        required, methods = True, {}
        for token in re.split(r'(@optional|@required|;)', m.group(4)):
            if token in ('@optional', '@required'):
                required = token == '@required'
                continue
            declaration = token.strip()
            if not required or unavailable_on_macos(declaration):
                continue
            if declaration.startswith('-'):
                if (name := selector(declaration)):
                    methods[name] = m.group(1)
            elif declaration.startswith('@property'):
                attributes = re.match(r'@property\s*(\(([^)]*)\))?', declaration).group(2) or ''
                names = re.findall(r'\**\s*(\w+)\s*$', MACRO_CALL.sub('', declaration))
                if not names:
                    continue
                getter = re.search(r'getter\s*=\s*(\w+)', attributes)
                methods[getter.group(1) if getter else names[0]] = m.group(1)
                if 'readonly' not in attributes:
                    methods['set' + names[0][0].upper() + names[0][1:] + ':'] = m.group(1)
        table[m.group(1)] = (parents, methods)
    return table


def required(table, name, seen=None):
    seen = seen if seen is not None else set()
    if name in seen or name not in table:
        return {}
    seen.add(name)
    parents, methods = table[name]
    out = {}
    for parent in parents:
        out.update(required(table, parent, seen))
    out.update(methods)
    return out


def frontend():
    text = uncomment(FRONTEND.read_text())
    macros = {}
    for m in re.finditer(r'^#define\s+(\w+)\s*\\\n((?:.*\\\n)*.*)$', text, re.M):
        macros[m.group(1)] = m.group(2).replace('\\\n', '\n')
    supers, implemented = {}, {}

    def methods_of(body):
        found = set()
        for d in re.finditer(r'^\s*-\s*' + TYPE + r'[^{;]*?(?=\{)', body, re.M):
            if (name := selector(d.group(0))):
                found.add(name)
        return found

    def properties_of(body):
        found = set()
        for p in re.finditer(r'@property\s*(\(([^)]*)\))?[^;]*?(\w+)\s*;', body):
            attributes, name = p.group(2) or '', p.group(3)
            getter = re.search(r'getter\s*=\s*(\w+)', attributes)
            found.add(getter.group(1) if getter else name)
            if 'readonly' not in attributes:
                found.add('set' + name[0].upper() + name[1:] + ':')
        return found

    for m in re.finditer(r'@interface\s+(\w+)\s*(?::\s*(\w+))?[^\n]*\n(.*?)@end', text, re.S):
        if m.group(2):
            supers[m.group(1)] = m.group(2)
        implemented.setdefault(m.group(1), set()).update(properties_of(m.group(3)))
    for m in re.finditer(r'@implementation\s+(\w+)(.*?)@end', text, re.S):
        body = m.group(2)
        found = methods_of(body)
        for name, expansion in macros.items():
            if re.search(r'^\s*' + name + r'\s*$', body, re.M):
                found |= methods_of(expansion)
        implemented.setdefault(m.group(1), set()).update(found)
    table = re.search(r'conformances\[\]\[2\]=\{(.*?)\};', text, re.S).group(1)
    pairs = re.findall(r'\{"(\w+)","(\w+)"\}', table)
    return pairs, supers, implemented


def main():
    build = Path(sys.argv[1])
    directory = tomllib.loads((ROOT / 'pins/kernel-build.lock.toml').read_text())['mac_sdk']['directory']
    roots = [build / 'driver-inputs' / directory, build / 'turnip' / directory]
    headers = next((r / 'System/Library/Frameworks/Metal.framework/Headers' for r in roots
                    if (r / 'System/Library/Frameworks/Metal.framework/Headers').is_dir()), None)
    if headers is None:
        sys.exit(f'no {directory} with Metal headers under {build}')
    table = protocols(headers)
    pairs, supers, implemented = frontend()

    def has(cls, name):
        while cls:
            if name in implemented.get(cls, ()):
                return True
            cls = supers.get(cls)
        return False

    missing = set()
    for cls, protocol in pairs:
        if protocol not in table:
            continue
        for name in required(table, protocol):
            if not has(cls, name):
                missing.add((cls, name))
    if '--list' in sys.argv:
        for cls, name in sorted(missing):
            print(cls, name)
        return
    listed, group = {}, None
    for number, line in enumerate(ALLOWLIST.read_text().splitlines(), 1):
        line = line.split('#', 1)[0].strip()
        if not line:
            continue
        if line.startswith('['):
            group = line
            if not re.match(r'\[(noop|gap): .+\]$', group):
                sys.exit(f'{ALLOWLIST.name}:{number}: a group is [noop: <why nil/0 is right>] or [gap: <what is missing>]')
            continue
        cls, name = line.split()
        if group is None or (cls, name) in listed:
            sys.exit(f'{ALLOWLIST.name}:{number}: {cls} {name} outside a group or listed twice')
        listed[(cls, name)] = group
    errors = [f'{cls} {name}: a required Metal method the frontend answers nil; implement it or list it with the reason'
              for cls, name in sorted(missing - set(listed))]
    errors += [f'{cls} {name}: listed in {ALLOWLIST.name} but implemented or not required; remove the entry'
               for cls, name in sorted(set(listed) - missing)]
    if errors:
        sys.exit('\n'.join(errors))
    gaps = sum(1 for group in listed.values() if group.startswith('[gap'))
    print(f'protocol_coverage: PASS ({len(pairs)} classes, {len(listed) - gaps} no-ops, {gaps} known gaps)')


main()
