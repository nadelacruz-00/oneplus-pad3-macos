#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Receive frame-pacing.html results POSTed in auto mode and save each as raf-<label>-<workload>-<time>.json.

  python3 -I tools/frame-pacing/receive.py <out_dir> [--bind 0.0.0.0] [--port 8000] [--count 5]

Binds to the lab-cable address only (the host firewall allows TCP 8000 there); exits after --count results.
"""
import argparse
import json
import re
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path

ap = argparse.ArgumentParser()
ap.add_argument('out_dir')
ap.add_argument('--bind', default='0.0.0.0')
ap.add_argument('--port', type=int, default=8000)
ap.add_argument('--count', type=int, default=5)
args = ap.parse_args()
out = Path(args.out_dir)
out.mkdir(parents=True, exist_ok=True)
received = 0


class Handler(BaseHTTPRequestHandler):
    def do_POST(self):
        global received
        length = min(int(self.headers.get('Content-Length', 0)), 8 << 20)
        body = self.rfile.read(length)
        try:
            data = json.loads(body)
            assert data.get('kind') == 'raf'
            safe = lambda v: re.sub(r'[^A-Za-z0-9._-]', '_', str(v))[:40]
            name = f"raf-{safe(data.get('label'))}-{safe(data.get('workload'))}-{safe(data.get('started', ''))}.json"
            (out / name).write_bytes(body)
            received += 1
            s = data.get('summary', {})
            print(f"saved {name}: {s.get('frames')} frames, {s.get('avg_fps', 0):.1f} FPS, P99 {s.get('p99', 0):.2f} ms", flush=True)
            self.send_response(204)
        except Exception as e:
            print(f'rejected a POST: {e}', flush=True)
            self.send_response(400)
        self.send_header('Access-Control-Allow-Origin', '*')
        self.end_headers()

    def log_message(self, *a):
        pass


server = HTTPServer((args.bind, args.port), Handler)
print(f'listening on {args.bind}:{args.port}, saving to {out}', flush=True)
while received < args.count:
    server.handle_request()
print('done', flush=True)
