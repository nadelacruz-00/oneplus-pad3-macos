#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""The board's Apple device tree, made by UniXNU's own generator (unixnu/devicetree.py generate): hardware from the compiled
board DTS, the board from board.toml, the identity from its own table.

The [arm-io.*] nodes of configs/k27-gop-display.toml go under /arm-io: /arm-io/gop-display, the display nub of NativeGopDisplay on
  the boot framebuffer.
Environment: UNIXNU_RESEARCH, the directory that holds UniXNU/scripts.
"""
import argparse
import contextlib
import os
import struct
import sys
from pathlib import Path

DEVICE = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(os.environ['UNIXNU_RESEARCH']) / 'UniXNU/scripts'))
from unixnu.config import load_toml  # noqa: E402
from unixnu import devicetree  # noqa: E402
from unixnu.devicetree import generate  # noqa: E402
from unixnu.profiles import merge  # noqa: E402


@contextlib.contextmanager
def arm_io_children(extra):
    """generate() with more /arm-io children: UniXNU's generator makes /arm-io from the DTS's unixnu,adt-name entries only, through
    its module-level node(), which this wraps for the duration."""
    original = devicetree.node

    def node(name, properties=(), children=()):
        return original(name, properties, [*children, *extra] if name == 'arm-io' else children)
    devicetree.node = node
    try:
        yield
    finally:
        devicetree.node = original


def main():
    p = argparse.ArgumentParser()
    p.add_argument('output', type=Path)
    p.add_argument('--unique-chip-id', required=True)
    p.add_argument('--data', action='store_true', help='the payload carries a Data seed (its /chosen/memory-map slot)')
    p.add_argument('--trust', action='store_true', help='the payload carries a trust cache (its /chosen/memory-map slot)')
    p.add_argument('--dtb-in', type=Path, required=True, help='the hardware DTB compiled from the board DTS')
    p.add_argument('--identity', type=Path, required=True)
    p.add_argument('--root-volume-uuid')
    a = p.parse_args()
    board = load_toml(DEVICE / 'board.toml')
    board.pop('adt', None)
    board.get('payload', {}).pop('adt', None)
    config = merge(board, load_toml(a.identity))
    if a.root_volume_uuid:
        config['payload']['adt']['root_match_volume_uuid'] = a.root_volume_uuid.upper()
    nodes = load_toml(DEVICE / 'configs/k27-gop-display.toml').get('arm-io', {})
    extra = [devicetree.platform_node(name, table) for name, table in nodes.items()]
    # macOS H4 metadata. The opt-in Sm8750Bluetooth worker supplies the private
    # address to this node and its registered IOService; no Apple UART driver matches it.
    extra.append(devicetree.node('bluetooth', [('device_type', b'bluetooth\0'),
                                              ('transport-encoding', struct.pack('<I', 1)),
                                              ('transport-speed', struct.pack('<I', 3200000))]))
    with arm_io_children(extra):
        tree = generate(a.dtb_in, config, unique_chip_id=a.unique_chip_id, data=a.data, trust=a.trust)
    a.output.write_bytes(tree)
    print(f'{a.output}: {len(tree)} bytes')


if __name__ == '__main__':
    main()
