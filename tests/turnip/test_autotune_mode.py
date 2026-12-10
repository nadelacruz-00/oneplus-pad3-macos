# SPDX-License-Identifier: BSD-2-Clause-Patent
"""The render mode of passes with memoryless attachments and of passes whose draws read their own attachments is the
autotuner's to pick, and a fetching draw's read of its target counts in the bandwidth it weighs.

Run against src/freedreno/vulkan of the pinned Mesa with userland/turnip/patches applied.
"""
import re
import sys
from pathlib import Path

root = Path(sys.argv[1])
autotune = (root / 'tu_autotune.cc').read_text()
cmd = (root / 'tu_cmd_buffer.cc').read_text()


def between(text, first, after):
    start = text.index(first)
    return text[start:text.index(after, start)]


failures = []

# Everything get_optimal_mode decides before the autotuner proper (its default mode comes next).
early = between(autotune, 'tu_autotune::get_optimal_mode(', 'constexpr render_mode default_mode')
for what, pattern in (('a pass reading its own attachments', r'reads_own_attachments'),
                      ('an unbacked (memoryless) attachment', r'mem->bo|->lazy\b|lazily allocated')):
    if re.search(pattern, early, re.I):
        failures.append(f'get_optimal_mode fixes the mode for {what} before the autotuner weighs it')

# The multisampled unstored rule (measured) stays.
if 'att->samples > 1 && !att->store && !att->store_stencil' not in early:
    failures.append('the unstored multisample rule is gone from get_optimal_mode')

draw = between(cmd, 'tu6_draw_common(struct tu_cmd_buffer *cmd,', '\n}\n')
fetch = re.search(r'if \(const char \*why = tu_draw_reads_own_attachments\(cmd\)\) \{(.*?)\n   \}', draw, re.S)
if not fetch:
    failures.append('tu6_draw_common no longer asks whether the draw reads its own attachments')
else:
    body = fetch.group(1)
    if 'rp->drawcall_bandwidth_per_sample_sum += cmd->state.bandwidth.color_bandwidth_per_sample' not in body:
        failures.append("a fetching draw's read of its target is not counted in the pass's bandwidth")
    if 'tu_sysmem_feedback_flush<CHIP>(cmd, cs, why)' not in body:
        failures.append('a fetching draw in a sysmem pass no longer waits for the writes before it (0029)')

for f in failures:
    print('FAIL', f)
if failures:
    sys.exit(1)
print('autotune mode: transient and fetching passes left to the autotuner; fetch reads counted; sysmem fetch flushed')
