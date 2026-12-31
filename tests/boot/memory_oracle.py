# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Reference model of boot/darwin/ErhaiMemoryFdt.c: the UEFI memory table SEC plans from a live device tree and the
/chosen memory properties DarwinLoader writes. The host tests compare the C code with it."""
from pathlib import Path
import re
import runpy
import struct

ROOT = Path(__file__).resolve().parents[2]
MEMORY = runpy.run_path(str(ROOT / 'tools/erhai-memory.py'))
pairs, subtract = MEMORY['pairs'], MEMORY['subtract']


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
    dts = runpy.run_path(str(ROOT/'tools/board.py'))['DTS'].read_text()
    match = re.search(r'ramoops@[0-9a-f]+\s*\{[^}]*reg\s*=\s*<([^>]+)>',dts)
    a,b = pairs(struct.pack('>4I',*(int(x,0) for x in match[1].split())))[0]
    additions.append(row('Ramoops',a,b,'AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN'))
    return ''.join(rows).replace('  // Other Memory Regions',''.join(additions)+'  // Other Memory Regions'), subtract(low,fixed)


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
