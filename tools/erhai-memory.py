#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Extract shareable physical RAM intervals from the target's live flattened device tree."""
import argparse
import json
from pathlib import Path
import re
import struct

ROOT = Path(__file__).resolve().parents[1]
PAGE = 4096


def merge(intervals):
    out = []
    for start, end in sorted(intervals):
        if start >= end:
            continue
        if out and start <= out[-1][1]:
            out[-1][1] = max(end, out[-1][1])
        else:
            out.append([start, end])
    return out


def subtract(ranges, holes):
    result = []
    for a, b in merge(ranges):
        for c, d in merge(holes):
            if d <= a or c >= b:
                continue
            if a < c:
                result.append([a, c])
            a = max(a, d)
        if a < b:
            result.append([a, b])
    return result


def nodes(blob):
    magic, size, off, strings, reserves, _, _, _, string_size, struct_size = struct.unpack_from('>10I', blob)
    if magic != 0xd00dfeed or size > len(blob) or off + struct_size > size or strings + string_size > size:
        raise ValueError('Invalid flattened device tree')
    reserved = []
    while True:
        a, n = struct.unpack_from('>QQ', blob, reserves)
        reserves += 16
        if a == n == 0:
            break
        reserved.append([a, a+n])
    props, stack = {}, []
    while True:
        tag, = struct.unpack_from('>I', blob, off)
        off += 4
        if tag == 1:
            end = blob.index(0, off)
            stack.append(blob[off:end].decode())
            off = (end + 4) & ~3
        elif tag == 2:
            stack.pop()
        elif tag == 3:
            n, key = struct.unpack_from('>II', blob, off)
            off += 8
            key = blob[strings+key:blob.index(0, strings+key)].decode()
            props.setdefault('/'.join(stack), {})[key] = blob[off:off+n]
            off = (off+n+3) & ~3
        elif tag == 9:
            return props, reserved
        elif tag != 4:
            raise ValueError('Invalid FDT structure token')


def pairs(data):
    return [[a, a+n] for a, n in struct.iter_unpack('>QQ', data) if n]


def extract(path):
    dt, retained = nodes(path.read_bytes())
    for node in ('', '/reserved-memory'):
        if any(int.from_bytes(dt[node][key], 'big') != 2 for key in ('#address-cells', '#size-cells')):
            raise ValueError('Expected two address and two size cells')
    banks = []
    for k, v in dt['/ddr-regions'].items():
        if re.fullmatch(r'region[0-9]+', k):
            banks.extend(pairs(v[:16]))
    banks.sort()
    hlos = []
    for path, prop in dt.items():
        if prop.get('status', b'okay\0').rstrip(b'\0') not in (b'ok', b'okay'):
            continue
        if path.count('/') == 1 and prop.get('device_type') == b'memory\0':
            hlos.extend(pairs(prop['reg']))
        if path.startswith('/reserved-memory/') and path.count('/') == 2 and 'reg' in prop:
            retained.extend(pairs(prop['reg']))
    layout = physical_layout(banks, hlos, retained)
    return {name: layout[name] for name in ('banks', 'granted', 'reserved')}


def physical_layout(banks, hlos, reserved):
    retained = list(reserved)
    for rows in (banks, hlos, reserved):
        if any(type(a) is not int or type(b) is not int or not 0 <= a < b < 1 << 64 for a,b in rows):
            raise ValueError('A RAM interval has invalid endpoints')
    banks = sorted(banks)
    if any(b > c for (_,b),(c,_) in zip(banks,banks[1:])):
        raise ValueError('DDR banks overlap')
    # Include the board's firmware display, hypervisor and ramoops reservations
    # even when ABL omits their named nodes in the live Linux FDT.
    board = (ROOT / 'boards/erhai/erhai.dts').read_text().split('reserved-memory {', 1)[1].split('\n    };', 1)[0]
    for cells in re.findall(r'\breg\s*=\s*<([^>]+)>', board):
        retained.extend(pairs(struct.pack('>4I', *(int(x, 0) for x in cells.split()))))
    hlos = merge(hlos)
    if not banks or not hlos or subtract(hlos, banks):
        raise ValueError('Missing or inconsistent DDR banks and ABL grants')
    held = merge([[a & -PAGE, (b+PAGE-1) & -PAGE] for a,b in retained])
    free = merge([[(a+PAGE-1) & -PAGE, b & -PAGE] for a,b in subtract(hlos, held)])
    low = [row for row in free if row[1] <= 1 << 32]
    high = [row for row in free if row[0] >= 1 << 32]
    if len(low)+len(high) != len(free) or not high:
        raise ValueError('Unexpected low/high DDR layout')
    span = [high[0][0], high[-1][1]]
    if len(banks) > 16 or len(low) > 128:
        raise ValueError("Map exceeds the XNU DDR or outside range capacity")
    if span[0] % (2 << 20):
        raise ValueError('The first high grant is not 2 MiB aligned')
    return dict(banks=banks, granted=hlos, reserved=subtract(hlos, free), main=high,
                excluded=subtract([span], high), outside=low)


def load(path):
    if not path or not Path(path).is_file():
        raise ValueError('Provide --memory-map from tools/erhai-memory.py --fdt TARGET.dtb --output erhai-memory.json')
    record = json.loads(Path(path).read_text())
    return physical_layout(record['banks'], record['granted'], record['reserved'])


def intersection(rows, start, end):
    return [[max(a,start),min(b,end)] for a,b in rows if a < end and start < b]


def fd_map(info, text):
    """Keep boot-owned low buffers until handoff; only offer real ABL pages."""
    low = info['outside']
    covered, fixed, rows = [], [], []
    row_pattern = re.compile(r'\s*\{"([^"]+)",\s*(0x[0-9a-f]+),\s*(0x[0-9a-f]+),\s*(.+?)\},', re.I)
    def row(name,a,b,attrs):
        return f'  {{"{name}", {a:#x}ULL, {b-a:#x}ULL, {attrs}}},\n'
    for line in text.splitlines(keepends=True):
        match = row_pattern.fullmatch(line.rstrip())
        if not match:
            rows.append(line)
            continue
        name, addr, size, attrs = match.groups()
        a = int(addr,16)
        b = a + int(size,16)
        spans = intersection(low, a,b)
        if not spans:
            rows.append(line)
            continue
        covered += spans
        if name == 'DXE_Heap':
            # SEC's HOB constructor uses the first contiguous heap by name.
            for i,(x,y) in enumerate(spans):
                rows.append(row(name if not i else f'DXE_Heap{i}',x,y,attrs))
        elif name in ('Kernel','PIL_Reserved'):
            for i,(x,y) in enumerate(subtract([[a,b]],spans)):
                rows.append(row(f'{name}Held{i}',x,y,attrs))
            for i,(x,y) in enumerate(spans):
                rows.append(row(f'{name}Boot{i}',x,y,'AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK_XN'))
        else:
            rows.append(line)
            # Device memory, which GetMemoryMap omits, and reserved or runtime
            # rows stay the firmware's.
            if any(word in attrs.split(',')[0] for word in ('NoHob','AddDev')) or re.search(r'\b(Reserv|RtData|RtCode|MmIO)\b',attrs):
                fixed += spans
    additions = []
    for i,(a,b) in enumerate(subtract(low,covered)):
        additions.append(row(f'ABL_Boot{i}',a,b,'AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK_XN'))
    for i,(a,b) in enumerate(info['main']):
        additions.append(row('XNU_RAM' if not i else f'XNU_RAM{i}',a,b,'AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK_XN'))
    # Map the complete retained console, framebuffer report and pmsg region.
    dts = (ROOT/'boards/erhai/erhai.dts').read_text()
    match = re.search(r'ramoops@[0-9a-f]+\s*\{[^}]*reg\s*=\s*<([^>]+)>',dts)
    a,b = pairs(struct.pack('>4I',*(int(x,0) for x in match[1].split())))[0]
    additions.append(row('Ramoops',a,b,'AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN'))
    return ''.join(rows).replace('  // Other Memory Regions',''.join(additions)+'  // Other Memory Regions'), subtract(low,fixed)


def c_header(info, eligible):
    main = info['main']
    lines = ['// SPDX-License-Identifier: BSD-2-Clause-Patent', 'struct memory_run { UINT64 base, size; };',
             f'#define MAIN_BASE {main[0][0]:#x}ULL',f'#define MAIN_SPAN {main[-1][1]-main[0][0]:#x}ULL',
             f'#define MAIN_USABLE {sum(b-a for a,b in main):#x}ULL']
    for key,rows in [('DdrBanks',info['banks']),('MainHoles',info['excluded']),('OutsideInput',info['outside']),
                     ('OutsideEligible',eligible)]:
        elems = ', '.join(f'{{{a:#x}ULL,{b-a:#x}ULL}}' for a,b in rows)
        lines += [f'static const struct memory_run {key}[] = {{{elems}}};']
    return '\n'.join(lines)+'\n'


def update_adt(blob, info):
    """Update only /chosen; preserve every unrelated byte and the board identity."""
    q = lambda n: struct.pack('<Q',n)
    packed = lambda ranges: b''.join(struct.pack('<QQ',a,b-a) for a,b in ranges)
    main = info['main']
    banks = info['banks']
    patches = {'dram-base':q(banks[0][0]), 'dram-size':q(sum(b-a for a,b in banks)),
               'darwinboot-dram-banks':packed(banks),'darwinboot-memory-size':q(main[-1][1]-main[0][0]),
               'darwinboot-memory-excluded':packed(info['excluded']),
               'darwinboot-memory-outside':packed(info['outside']).ljust(128*16,b'\0')}
    if len(info['outside'])>128:
        raise ValueError('Too many outside runs for the pinned kernel')
    def visit(off, depth):
        count,children = struct.unpack_from('<II',blob,off)
        off += 8
        props = []
        for _ in range(count):
            name,n = struct.unpack_from('<32sI',blob,off)
            data = blob[off+36:off+36+n]
            props.append((name.rstrip(b'\0'),data))
            off += 36 + (n+3 & ~3)
        if depth == 1 and dict(props).get(b'name',b'').rstrip(b'\0') == b'chosen':
            props = [(k,v) for k,v in props if k.decode() not in patches]
            props += [(k.encode(),v) for k,v in patches.items()]
        result=[struct.pack('<II',len(props),children)]
        for k,v in props:
            result.extend([struct.pack('<32sI',k,len(v)),v,bytes(-len(v)%4)])
        for _ in range(children):
            child,off=visit(off,depth+1)
            result.append(child)
        return b''.join(result),off
    result,end=visit(0,0)
    if end!=len(blob): raise ValueError('Invalid ADT length')
    return result


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--fdt', type=Path, required=True)
    p.add_argument('--output', type=Path, required=True)
    args = p.parse_args()
    info = extract(args.fdt)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(info, indent=2) + '\n')
    print(args.output)
