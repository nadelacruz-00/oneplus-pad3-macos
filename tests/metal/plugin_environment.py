# SPDX-License-Identifier: BSD-2-Clause-Patent
"""The Metal plugin runs when an app opens its first Metal device, beside the app's own threads: a setenv there can
reallocate environ under a thread reading it (#271). The sources built into the plugin may change the environment only in
WindowServer, and only to set CA_DISABLE_FRAMEBUFFER_COMPRESSION, which only WindowServer reads."""
from pathlib import Path
import re

SOURCES = (
    Path('userland/metal/macOS-DroidVM/overlay/metal'),
    Path('userland/metal/NativeMetal'),
    Path('userland/metal/NativeMetal/bridge'),
)
CALL = re.compile(r'\b(setenv|putenv|unsetenv|set_var|remove_var)\s*\(')

calls = []
for directory in SOURCES:
    for path in sorted(p for p in directory.iterdir() if p.is_file()):
        lines = path.read_text().splitlines()
        calls += [(path.name, lines[i - 1].strip(), line.strip()) for i, line in enumerate(lines) if CALL.search(line)]
allowed = ('NativeAdrenoMetalPlugin.mm', 'if (window)', 'setenv("CA_DISABLE_FRAMEBUFFER_COMPRESSION", "1", 1);')
assert calls == [allowed], f'environment changes other than the WindowServer one: {calls}'
source = (SOURCES[0] / 'NativeAdrenoMetalPlugin.mm').read_text()
assert len(re.findall(r'\bwindow\s*=', source)) == 1, 'window is assigned more than once'
assert 'const bool window = !strcmp(getprogname(), "WindowServer");' in source, 'window is not the WindowServer check'
