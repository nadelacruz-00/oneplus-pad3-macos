#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""G0 frame-pacing report (docs/handbook/08-gpu-display.md).

Inputs (any number, mixed):
  *.json    saved by tools/frame-pacing/frame-pacing.html (requestAnimationFrame intervals; any OS / browser)
  other     snapshots from tools/frame-pacing/collect-macos.sh (the kernel's X1EFrameTrace property, bare-metal macOS)

Supports X1EFrameTrace v1 (32 B) and v2 (48 B, with vblOffsetUs / gpuWaitUs / gpuMHz / flags / vblPeriodUs),
exact ##X1FT-WINDOW-START / END## markers (or --ktrace-window / --window-ns), Safari 1 ms rAF quantization awareness,
and optional --counters / --freq-log summaries.
"""
import argparse
import csv
import json
import math
import plistlib
import re
import statistics
import struct
import sys
from pathlib import Path

HEADER = struct.Struct('<IHHIIIIII')        # magic, version, recordSize, refreshHz, panelMilliHz, count, lastSeq, merged, reserved (32 B)
RECORD_V1 = struct.Struct('<IIQIIII')       # seq, tick, submitNs, programUs, readyUs, presentUs, hwFrame (32 B)
RECORD_V2 = struct.Struct('<IIQIIIIIIHHI')  # + vblOffsetUs, gpuWaitUs, gpuMHz, flags, vblPeriodUs (48 B)
MAGIC = int.from_bytes(b'X1FT', 'big')
MARKER = '##X1FT-SNAPSHOT##'
WIN_START_RE = re.compile(r'^##X1FT-WINDOW-START\s+(\d+)##$', re.MULTILINE)
WIN_END_RE = re.compile(r'^##X1FT-WINDOW-END\s+(\d+)##$', re.MULTILINE)

FLAG_FLIPPED = 1 << 0
FLAG_LATE_WORK = 1 << 1
FLAG_GPU_TIMEOUT = 1 << 2


def pct(sorted_values, p):
    if not sorted_values:
        return 0.0
    k = max(0, min(len(sorted_values) - 1, math.ceil(len(sorted_values) * p / 100) - 1))
    return sorted_values[k]


def interval_stats(intervals_ms, hz):
    s = sorted(intervals_ms)
    n = len(s)
    total = sum(s)
    period = 1000.0 / hz
    worst = s[-max(1, n // 100):] if n else []
    return {
        'frames': n,
        'avg_fps': n / (total / 1000.0) if total else 0.0,
        'p50_ms': pct(s, 50), 'p95_ms': pct(s, 95), 'p99_ms': pct(s, 99), 'max_ms': s[-1] if n else 0.0,
        'one_pct_low_fps': 1000.0 / statistics.fmean(worst) if worst else 0.0,
        # a frame that took longer than 1.5 refresh periods missed at least one vblank
        'missed_pct': 100.0 * sum(1 for v in s if v > 1.5 * period) / n if n else 0.0,
    }


def tier_a(st, hz, quantized_1ms=False):
    """Handbook 08 §1.3 tier A, scaled from NativeMetal's 120 Hz gate; 5 % jitter + optional 0.5 ms 1ms-quantization pad."""
    period = 1000.0 / hz
    q_pad = 0.5 if quantized_1ms else 0.0
    checks = {
        f'avg >= {0.983 * hz:.1f} FPS': st['avg_fps'] >= 0.983 * hz,
        f'P50 <= {period:.2f} ms': st['p50_ms'] <= period * 1.05 + q_pad,
        f'P95 <= {period:.2f} ms': st['p95_ms'] <= period * 1.05 + q_pad,
        f'P99 <= {1.5 * period:.2f} ms': st['p99_ms'] <= 1.5 * period * 1.05 + q_pad,
        f'1% low >= {0.833 * hz:.1f} FPS': st['one_pct_low_fps'] >= 0.833 * hz,
        'missed <= 0.5 %': st['missed_pct'] <= 0.5,
    }
    return all(checks.values()), checks


def tier_b(st, hz, quantized_1ms=False):
    """Handbook 08 §1.3 tier B (Liquid Glass / multi-window / video); 5 % jitter + optional 0.5 ms 1ms-quantization pad."""
    period = 1000.0 / hz
    q_pad = 0.5 if quantized_1ms else 0.0
    avg_min = 55.0 if abs(hz - 60.0) < 0.5 else (82.0 if abs(hz - 90.0) < 0.5 else round(hz * 0.911, 1))
    p95_max = 1.2 * period
    p99_max = 2.0 * period
    low_min = 64.0 if abs(hz - 90.0) < 0.5 else round(hz * 64.0 / 90.0, 1)
    checks = {
        f'avg >= {avg_min:.1f} FPS': st['avg_fps'] >= avg_min,
        f'P95 <= {p95_max:.2f} ms': st['p95_ms'] <= p95_max * 1.05 + q_pad,
        f'P99 <= {p99_max:.2f} ms': st['p99_ms'] <= p99_max * 1.05 + q_pad,
        f'1% low >= {low_min:.1f} FPS': st['one_pct_low_fps'] >= low_min,
    }
    return all(checks.values()), checks


def guess_hz(intervals_ms):
    if not intervals_ms:
        return 60
    med = statistics.median(intervals_ms)
    return min((60, 90, 120, 144), key=lambda hz: abs(1000.0 / hz - med))


def load_raf(path):
    data = json.loads(Path(path).read_text())
    if data.get('kind') != 'raf':
        raise ValueError('not a frame-pacing.html result')
    intervals = data['intervals_ms']
    quantized_1ms = bool(intervals) and all(abs(v - round(v)) < 1e-6 for v in intervals)
    return {
        'source': 'raf', 'label': data.get('label'), 'workload': data.get('workload'),
        'user_agent': data.get('user_agent'), 'intervals_ms': intervals, 'hz_hint': None,
        'quantized_1ms': quantized_1ms,
    }


def load_ktrace(path, window=None, window_ns=None):
    text = Path(path).read_text(errors='replace')
    m_start = WIN_START_RE.search(text)
    m_end = WIN_END_RE.search(text)
    marker_ns = None
    if m_start and m_end:
        s_ns, e_ns = int(m_start.group(1)), int(m_end.group(1))
        if s_ns > 0 and e_ns > s_ns:
            marker_ns = (s_ns, e_ns)

    records, header = {}, None
    trace_ver = 1
    for chunk in text.split(MARKER):
        chunk = chunk.strip()
        if not chunk or chunk.startswith('##X1FT-WINDOW-'):
            continue
        # Strip trailing ##X1FT-WINDOW-END ...## if attached to the last chunk
        end_idx = chunk.find('##X1FT-WINDOW-END')
        if end_idx != -1:
            chunk = chunk[:end_idx].strip()
        if not chunk:
            continue
        try:
            entries = plistlib.loads(chunk.encode())
        except Exception:
            continue
        for entry in entries if isinstance(entries, list) else [entries]:
            blob = entry.get('X1EFrameTrace') if isinstance(entry, dict) else None
            if not blob or len(blob) < HEADER.size:
                continue
            h = HEADER.unpack_from(blob, 0)
            if h[0] != MAGIC:
                raise ValueError(f'unexpected X1EFrameTrace magic {h[0]:#x}')
            ver, rec_sz = h[1], h[2]
            if ver == 1 and rec_sz == RECORD_V1.size:
                rec_struct = RECORD_V1
            elif ver == 2 and rec_sz == RECORD_V2.size:
                rec_struct = RECORD_V2
            else:
                raise ValueError(f'unexpected X1EFrameTrace version/size {ver}/{rec_sz}')
            trace_ver = ver
            header = h
            for i in range(h[5]):
                r = rec_struct.unpack_from(blob, HEADER.size + i * rec_sz)
                old = records.get(r[0])
                if old is None or (r[5] and not old[5]) or (ver >= 2 and r[4] and not old[4]):
                    records[r[0]] = r
    if not records:
        raise ValueError('no X1EFrameTrace records')

    seqs = sorted(records)
    frames = [records[s] for s in seqs]
    presented = [r for r in frames if r[5]]

    trim_mode = 'none'
    if window:
        end = max(r[2] + r[5] * 1000 for r in presented)
        lo, hi = end - window[0] * 1e9, end - window[1] * 1e9
        presented = [r for r in presented if lo <= r[2] + r[5] * 1000 <= hi]
        trim_mode = f'ktrace-window {window[0]}..{window[1]}s'
    elif window_ns:
        lo, hi = window_ns
        presented = [r for r in presented if lo <= r[2] + r[5] * 1000 <= hi]
        trim_mode = 'window-ns'
    elif marker_ns:
        lo, hi = marker_ns
        presented = [r for r in presented if lo <= r[2] + r[5] * 1000 <= hi]
        trim_mode = 'auto-markers'

    present_ns = [r[2] + r[5] * 1000 for r in presented]
    intervals = [(b - a) / 1e6 for a, b in zip(present_ns, present_ns[1:]) if b > a]
    hw = [r[6] for r in presented if r[6]]
    hw_deltas = [(b - a) & 0xffffffff for a, b in zip(hw, hw[1:])]
    hw_hist = {str(k): sum(1 for d in hw_deltas if (d if d < 5 else 5) == k) for k in range(6)}
    lat = sorted(r[5] / 1000.0 for r in presented)
    ready = sorted(r[4] / 1000.0 for r in presented if r[4])
    gaps = sum(1 for a, b in zip(seqs, seqs[1:]) if b != a + 1)

    kernel_info = {
        'version': trace_ver,
        'trim_mode': trim_mode,
        'records': len(frames), 'presented': len(presented), 'not_presented': len(frames) - len(presented),
        'seq_gaps': gaps, 'merged_since_boot': header[7] if header else None,
        'grid_hz': header[3] if header else None, 'panel_mhz': header[4] if header else None,
        'submit_to_present_ms': {'p50': pct(lat, 50), 'p95': pct(lat, 95), 'p99': pct(lat, 99)},
        'submit_to_ready_ms': {'p50': pct(ready, 50), 'p99': pct(ready, 99)},
        'panel_frames_per_present': hw_hist,
    }

    if trace_ver >= 2:
        vbl_off = sorted(r[7] / 1000.0 for r in presented)
        gpu_wait = sorted(r[8] / 1000.0 for r in presented)
        gpu_mhz = sorted(r[9] for r in presented if r[9] > 0)
        all_flags = [r[10] for r in frames]
        pres_flags = [r[10] for r in presented]
        kernel_info['v2'] = {
            'vbl_arrival_ms': {
                'p50': pct(vbl_off, 50), 'p95': pct(vbl_off, 95), 'p99': pct(vbl_off, 99),
            },
            'gpu_wait_ms': {
                'p50': pct(gpu_wait, 50), 'p95': pct(gpu_wait, 95),
                'p99': pct(gpu_wait, 99), 'max': gpu_wait[-1] if gpu_wait else 0.0,
            },
            'gpu_mhz': {
                'samples': len(gpu_mhz),
                'min': gpu_mhz[0] if gpu_mhz else 0,
                'p50': pct(gpu_mhz, 50),
                'max': gpu_mhz[-1] if gpu_mhz else 0,
                'le_390_pct': (100.0 * sum(1 for m in gpu_mhz if m <= 390) / len(gpu_mhz)) if gpu_mhz else 0.0,
            },
            'flags': {
                'flipped': sum(1 for f in pres_flags if f & FLAG_FLIPPED),
                'late_work': sum(1 for f in pres_flags if f & FLAG_LATE_WORK),
                'gpu_timeout': sum(1 for f in all_flags if f & FLAG_GPU_TIMEOUT),
            },
        }

    return {
        'source': 'ktrace', 'label': Path(path).stem, 'workload': None, 'intervals_ms': intervals,
        'hz_hint': (header[4] / 1000.0) if header and header[4] else (header[3] if header else None),
        'quantized_1ms': False,
        'kernel': kernel_info,
    }


def parse_counters(path):
    txt = Path(path).read_text(errors='replace')
    info = {}
    m_pid = re.search(r'^#\s*WindowServer pid:\s*(\S+)', txt, re.MULTILINE)
    info['ws_pid'] = m_pid.group(1) if m_pid else None
    for key in ('X1EGpuResets', 'X1EGpuRecoveryFailures', 'X1EGpuIrqTimeouts',
                'X1EDpuFlipFallbacks', 'X1EDpuUnderrunCount'):
        m = re.search(rf'"{key}"\s*=\s*(\d+)', txt)
        info[key] = int(m.group(1)) if m else None
    m_oldw = re.search(r'"X1EScanoutSync"\s*=.*?\boldW=(\d+)', txt)
    info['oldW'] = int(m_oldw.group(1)) if m_oldw else None
    return info


def summarize_freq_csv(path):
    mhz_vals, cpu_vals = [], []
    with Path(path).open() as f:
        for row in csv.DictReader(f):
            try:
                m = int(row.get('gpu_mhz', 0) or 0)
                if m > 0:
                    mhz_vals.append(m)
                c = float(row.get('ws_cpu_pct', 0) or 0)
                cpu_vals.append(c)
            except ValueError:
                continue
    mhz_s = sorted(mhz_vals)
    cpu_s = sorted(cpu_vals)
    return {
        'samples': len(mhz_s),
        'gpu_mhz_min': mhz_s[0] if mhz_s else 0,
        'gpu_mhz_p50': pct(mhz_s, 50),
        'gpu_mhz_max': mhz_s[-1] if mhz_s else 0,
        'gpu_le_390_pct': (100.0 * sum(1 for x in mhz_s if x <= 390) / len(mhz_s)) if mhz_s else 0.0,
        'ws_cpu_avg': statistics.fmean(cpu_s) if cpu_s else 0.0,
        'ws_cpu_max': cpu_s[-1] if cpu_s else 0.0,
    }


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('inputs', nargs='+')
    ap.add_argument('--hz', type=float, help='refresh rate for the gate (default: from the data)')
    ap.add_argument('--json', help='also write the results to this JSON file')
    ap.add_argument('--ktrace-window', nargs=2, type=float, metavar=('FROM_END', 'TO_END'),
                    help='kernel traces: keep presents between FROM_END and TO_END seconds before the last present')
    ap.add_argument('--window-ns', nargs=2, type=int, metavar=('START_NS', 'END_NS'),
                    help='kernel traces: keep presents within [START_NS, END_NS]')
    ap.add_argument('--counters', nargs=2, metavar=('BEFORE', 'AFTER'),
                    help='compare two tools/lab/gpu-counters.sh snapshots')
    ap.add_argument('--freq-log', help='optional CSV from X1E_COLLECT_FREQ_OUT')
    args = ap.parse_args()

    results = []
    for path in args.inputs:
        try:
            run = load_raf(path) if path.endswith('.json') else load_ktrace(path, args.ktrace_window, args.window_ns)
        except Exception as e:
            print(f'{path}: {e}', file=sys.stderr)
            continue
        hz = args.hz or (round(run['hz_hint']) if run['hz_hint'] else guess_hz(run['intervals_ms']))
        st = interval_stats(run['intervals_ms'], hz)
        q1 = run.get('quantized_1ms', False)
        ok, checks = tier_a(st, hz, quantized_1ms=q1)
        ok_b, checks_b = tier_b(st, hz, quantized_1ms=q1)
        run.pop('intervals_ms')
        run.update({
            'path': path, 'hz': hz, 'stats': st,
            'tier_a': ok, 'tier_a_checks': checks,
            'tier_b': ok_b, 'tier_b_checks': checks_b,
        })
        results.append(run)

        q_note = ' · 1ms-quantized' if q1 else ''
        print(f"== {path}")
        print(f"   {run['source']} · {run.get('label')} · {run.get('workload') or '-'} · gate at {hz:g} Hz{q_note}")
        print(f"   {st['frames']} intervals, avg {st['avg_fps']:.1f} FPS, 1% low {st['one_pct_low_fps']:.1f} FPS")
        print(f"   P50 {st['p50_ms']:.2f}  P95 {st['p95_ms']:.2f}  P99 {st['p99_ms']:.2f}  max {st['max_ms']:.2f} ms;"
              f" missed vblank {st['missed_pct']:.2f} %")
        if 'kernel' in run:
            k = run['kernel']
            print(f"   kernel(v{k['version']}, {k['trim_mode']}): {k['presented']}/{k['records']} frames presented,"
                  f" {k['seq_gaps']} gaps, {k['merged_since_boot']} merged since boot; grid {k['grid_hz']} Hz, panel {k['panel_mhz']} mHz")
            print(f"   submit->ready P50 {k['submit_to_ready_ms']['p50']:.2f} P99 {k['submit_to_ready_ms']['p99']:.2f} ms;"
                  f" submit->present P50 {k['submit_to_present_ms']['p50']:.2f} P99 {k['submit_to_present_ms']['p99']:.2f} ms")
            print(f"   panel frames per present: {k['panel_frames_per_present']}")
            if 'v2' in k:
                v2 = k['v2']
                va = v2['vbl_arrival_ms']
                gw = v2['gpu_wait_ms']
                gm = v2['gpu_mhz']
                fl = v2['flags']
                print(f"   v2 VBL->arrival: P50 {va['p50']:.2f} P95 {va['p95']:.2f} P99 {va['p99']:.2f} ms;"
                      f" GPU wait: P50 {gw['p50']:.2f} P95 {gw['p95']:.2f} P99 {gw['p99']:.2f} max {gw['max']:.2f} ms")
                print(f"   v2 GPU MHz: min {gm['min']} P50 {gm['p50']:.0f} max {gm['max']}"
                      f" (<=390 MHz: {gm['le_390_pct']:.1f}%);"
                      f" flags: flipped={fl['flipped']} lateWork={fl['late_work']} gpuTimeout={fl['gpu_timeout']}")
        print(f"   tier A: {'PASS' if ok else 'FAIL'} " + ', '.join(f"{name} {'ok' if v else 'NO'}" for name, v in checks.items()))
        if not ok:
            failed = [name for name, v in checks.items() if not v]
            if len(failed) == 1 and failed[0].startswith('1% low') and st['missed_pct'] <= 0.5:
                print("   note: tier A missed only on 1% low while missed <= 0.5 % (rare tail spike rather than sustained drops)")
        print(f"   tier B: {'PASS' if ok_b else 'FAIL'} " + ', '.join(f"{name} {'ok' if v else 'NO'}" for name, v in checks_b.items()))

    summary_extra = {}
    if args.counters:
        b = parse_counters(args.counters[0])
        a = parse_counters(args.counters[1])
        deltas = {}
        for k in ('X1EGpuResets', 'X1EGpuRecoveryFailures', 'X1EGpuIrqTimeouts',
                  'X1EDpuFlipFallbacks', 'X1EDpuUnderrunCount', 'oldW'):
            if b.get(k) is not None and a.get(k) is not None:
                deltas[k] = a[k] - b[k]
        ws_changed = (b.get('ws_pid') != a.get('ws_pid'))
        summary_extra['counters'] = {'before': b, 'after': a, 'deltas': deltas, 'ws_pid_changed': ws_changed}
        print("== Counters Summary")
        print(f"   WindowServer pid: {b.get('ws_pid')} -> {a.get('ws_pid')} (changed={ws_changed})")
        print("   deltas: " + ', '.join(f"{k}={v:+d}" for k, v in deltas.items()))

    if args.freq_log:
        fs = summarize_freq_csv(args.freq_log)
        summary_extra['freq_log'] = fs
        print("== Freq Log Summary")
        print(f"   GPU MHz: min {fs['gpu_mhz_min']} P50 {fs['gpu_mhz_p50']:.0f} max {fs['gpu_mhz_max']}"
              f" (<=390 MHz: {fs['gpu_le_390_pct']:.1f}%); WS CPU avg {fs['ws_cpu_avg']:.1f}% max {fs['ws_cpu_max']:.1f}%")

    if args.json:
        payload = results if not summary_extra else {'runs': results, **summary_extra}
        Path(args.json).write_text(json.dumps(payload, indent=2, ensure_ascii=False) + '\n')
    return 0 if results else 1


if __name__ == '__main__':
    sys.exit(main())
