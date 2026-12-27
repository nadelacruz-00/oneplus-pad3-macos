#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""The 27.3 line's KC base: kernelcache.release.mac17j (IM4P, LZFSE) -> the arm64e MH_FILESET Mach-O, checked against the pin.

  decompress-kernelcache.py IN.im4p OUT.bin --sha256 PIN

PIN is the SHA-256 of the decompressed Mach-O ([desktop_collection] in pins/kernel-build.lock.toml). Same steps as UniXNU's
scripts/unixnu/ipsw.py kernelcache(): the IM4P's payload, macOS compression_tool (LZFSE), the arm64 slice of a fat file.
"""
import argparse
import ctypes
import ctypes.util
import hashlib
import struct
import sys
from pathlib import Path


def decode_lzfse(payload):
    name = ctypes.util.find_library('lzfse') or 'liblzfse.so.1'
    lib = ctypes.CDLL(name)
    lib.lzfse_decode_scratch_size.restype = ctypes.c_size_t
    lib.lzfse_decode_buffer.argtypes = [
        ctypes.c_char_p, ctypes.c_size_t,
        ctypes.c_char_p, ctypes.c_size_t,
        ctypes.c_void_p,
    ]
    lib.lzfse_decode_buffer.restype = ctypes.c_size_t
    scratch = ctypes.create_string_buffer(lib.lzfse_decode_scratch_size())
    cap = max(len(payload) * 4, 64 << 20)
    while cap <= 512 << 20:
        out = ctypes.create_string_buffer(cap)
        n = lib.lzfse_decode_buffer(out, cap, payload, len(payload), scratch)
        if 0 < n < cap:
            return out.raw[:n]
        cap *= 2
    sys.exit('LZFSE kernelcache decode failed or exceeded 512 MiB')


def der(data, at):
    tag, length = data[at], data[at + 1]
    at += 2
    if length & 0x80:
        count = length & 0x7f
        length = int.from_bytes(data[at:at + count], 'big')
        at += count
    return tag, at, length


def im4p_payload(data):
    tag, start, length = der(data, 0)
    if tag != 0x30:
        sys.exit('not an IM4P')
    at, items = start, []
    while at < start + length:
        _, body, size = der(data, at)
        items.append(data[body:body + size])
        at = body + size
    if len(items) < 4 or items[0] != b'IM4P':
        sys.exit('not an IM4P')
    return items[3]


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('input', type=Path)
    p.add_argument('output', type=Path)
    p.add_argument('--sha256', required=True)
    a = p.parse_args()
    data = decode_lzfse(im4p_payload(a.input.read_bytes()))
    if data[:4] == b'\xca\xfe\xba\xbe':
        count = struct.unpack('>I', data[4:8])[0]
        slices = [struct.unpack('>5I', data[8 + 20 * i:28 + 20 * i]) for i in range(count)]
        arm64 = [s for s in slices if s[0] == 0x0100000c]
        if len(arm64) != 1:
            sys.exit('expected one arm64 slice')
        data = data[arm64[0][2]:arm64[0][2] + arm64[0][3]]
    if data[:4] != b'\xcf\xfa\xed\xfe':
        sys.exit('not a 64-bit Mach-O')
    digest = hashlib.sha256(data).hexdigest()
    if digest != a.sha256:
        sys.exit(f'sha256 {digest} differs from the pin {a.sha256}')
    a.output.write_bytes(data)
    kind, = struct.unpack_from('<I', data, 12)
    print(f'{a.output}: {len(data)} bytes, filetype {kind} ({"MH_FILESET" if kind == 12 else "?"}), sha256 {digest}')


if __name__ == '__main__':
    main()
