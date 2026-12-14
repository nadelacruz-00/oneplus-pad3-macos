#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Host tests for sm8750-usb-shell PTY relay backpressure, deadlock freedom, and respawn."""
import argparse
import os
from pathlib import Path
import select
import shutil
import subprocess
import sys
import tempfile
import termios
import time
import tty
import unittest

LINUX_SHIM_UTIL = '#include <pty.h>\n'
LINUX_SHIM_SYSCTL = (
    '#include <stddef.h>\n'
    'static inline int sysctlbyname(const char *n, void *p, size_t *l, void *np, size_t nl)\n'
    '{ (void)n; (void)p; (void)l; (void)np; (void)nl; return -1; }\n'
)

FAKE_SHELL = r'''#!/usr/bin/env python3
import os
from pathlib import Path
import sys
import termios
import time

mode = os.environ.get('TEST_MODE', 'echo')
if mode == 'echo':
    sys.stdout.write('SHELL_UP\n')
    sys.stdout.flush()
    for line in sys.stdin:
        text = line.strip()
        if text == 'exit':
            sys.exit(0)
        if text:
            sys.stdout.write(f'GOT:{text}\n')
            sys.stdout.flush()
    sys.exit(0)

if mode == 'deadlock':
    trigger = Path(os.environ['TEST_TRIGGER'])
    expected = int(os.environ['TEST_LINES'])
    sys.stdout.write('CHILD_READY\n')
    sys.stdout.flush()
    deadline = time.monotonic() + 15.0
    while not trigger.exists() and time.monotonic() < deadline:
        time.sleep(0.01)
    # Emit >64 KiB of output and run tcsetattr(TCSADRAIN) before reading stdin:
    # on XNU even 1 byte in t_outq blocks TCSADRAIN (TSA_OCOMPLETE); on Linux
    # >64 KiB fills the PTY master read buffer and blocks write(stdout). Both
    # deadlock if sm8750-usb-shell is stuck in a blocking write(master).
    sys.stdout.write('JOB_DONE\n')
    for i in range(1536):
        sys.stdout.write(f'OUT_{i:04d}_' + ('X' * 55) + '\n')
    sys.stdout.flush()
    attrs = termios.tcgetattr(0)
    termios.tcsetattr(0, termios.TCSADRAIN, attrs)
    sys.stdout.write('TCSADRAIN_OK\n')
    sys.stdout.flush()
    count = 0
    bad = 0
    while count < expected:
        line = sys.stdin.readline()
        if not line:
            break
        want = f'LINE_{count:04d}_' + ('Q' * 240) + '\n'
        if line != want:
            bad += 1
        count += 1
    sys.stdout.write(f'DRAINED={count} BAD={bad}\n')
    sys.stdout.flush()
    sys.exit(0)
'''


def process_cpu_seconds(pid):
    if sys.platform == 'linux':
        fields = Path(f'/proc/{pid}/stat').read_text().rsplit(')', 1)[1].split()
        ticks = int(fields[11]) + int(fields[12])
        return ticks / os.sysconf('SC_CLK_TCK')
    text = subprocess.run(['ps', '-o', 'time=', '-p', str(pid)], capture_output=True, text=True, check=True).stdout.strip()
    minutes, seconds = text.split(':') if ':' in text else ('0', text or '0')
    return int(minutes) * 60 + float(seconds)


class Sm8750UsbShellRelayTest(unittest.TestCase):
    source_path = None
    sanitize = False

    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(prefix='usb-shell-relay-')
        root = Path(cls.tmp.name)
        cls.helper = root / 'sm8750-usb-shell'
        cls.fake_shell = root / 'fake-shell.py'
        cls.fake_shell.write_text(FAKE_SHELL)
        cls.fake_shell.chmod(0o755)
        cmd = ['cc', '-O2', '-Wall', '-Wextra']
        if cls.sanitize:
            cmd += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all']
        if sys.platform == 'linux':
            inc = root / 'shim-include'
            (inc / 'sys').mkdir(parents=True)
            (inc / 'util.h').write_text(LINUX_SHIM_UTIL)
            (inc / 'sys/sysctl.h').write_text(LINUX_SHIM_SYSCTL)
            cmd += ['-I', str(inc), str(cls.source_path), '-lutil', '-o', str(cls.helper)]
        else:
            cmd += [str(cls.source_path), '-o', str(cls.helper)]
        subprocess.run(cmd, check=True)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def setUp(self):
        self.master, self.slave = os.openpty()
        self.device = os.ttyname(self.slave)
        tty.setraw(self.slave)
        attrs = termios.tcgetattr(self.slave)
        attrs[3] &= ~termios.ECHO
        termios.tcsetattr(self.slave, termios.TCSANOW, attrs)
        os.set_blocking(self.master, False)
        self.proc = None

    def tearDown(self):
        if self.proc is not None:
            if self.proc.poll() is None:
                self.proc.kill()
            self.proc.wait(timeout=5)
            if self.proc.stderr is not None:
                self.proc.stderr.close()
        os.close(self.slave)
        os.close(self.master)

    def start_helper(self, extra_env):
        env = dict(os.environ, **extra_env)
        self.proc = subprocess.Popen(
            [str(self.helper), self.device, str(self.fake_shell)],
            env=env, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE,
        )

    def pump_io(self, pending, stop_needle, timeout_s):
        got = bytearray()
        off = 0
        end = time.monotonic() + timeout_s
        while time.monotonic() < end:
            if stop_needle is not None and stop_needle in got and off >= len(pending):
                return bytes(got), off
            rfds = [self.master]
            wfds = [self.master] if off < len(pending) else []
            wait = max(0.0, min(0.05, end - time.monotonic()))
            r, w, _ = select.select(rfds, wfds, [], wait)
            if self.master in r:
                try:
                    chunk = os.read(self.master, 8192)
                    if chunk:
                        got.extend(chunk)
                except BlockingIOError:
                    pass
            if self.master in w and off < len(pending):
                try:
                    n = os.write(self.master, pending[off:off + 4096])
                    off += n
                except BlockingIOError:
                    pass
        return bytes(got), off

    def test_basic_relay_and_respawn(self):
        self.start_helper({'TEST_MODE': 'echo'})
        got, _ = self.pump_io(b'', b'SHELL_UP', 5.0)
        self.assertIn(b'a new shell on the tablet', got)
        self.assertIn(b'SHELL_UP', got)

        got, off = self.pump_io(b'ping-relay\n', b'GOT:ping-relay', 5.0)
        self.assertEqual(off, len(b'ping-relay\n'))
        self.assertIn(b'GOT:ping-relay', got)

        got, _ = self.pump_io(b'exit\n', b'SHELL_UP', 5.0)
        self.assertIn(b'a new shell on the tablet', got)
        self.assertIn(b'SHELL_UP', got)
        self.assertIsNone(self.proc.poll())

    def test_pty_input_backpressure_does_not_deadlock_output(self):
        trigger = Path(self.tmp.name) / 'trigger'
        if trigger.exists():
            trigger.unlink()
        line_count = 400
        payload = ''.join(f'LINE_{i:04d}_' + ('Q' * 240) + '\n' for i in range(line_count)).encode()
        self.start_helper({
            'TEST_MODE': 'deadlock',
            'TEST_TRIGGER': str(trigger),
            'TEST_LINES': str(line_count),
        })
        got, _ = self.pump_io(b'', b'CHILD_READY', 5.0)
        self.assertIn(b'CHILD_READY', got)

        # Fill the PTY input buffer while the child is busy and not reading stdin.
        _, sent = self.pump_io(payload, None, 0.5)
        self.assertGreater(sent, 0)

        # Verify the helper sleeps in select() rather than spinning while backpressured.
        cpu_before = process_cpu_seconds(self.proc.pid)
        time.sleep(0.5)
        cpu_delta = process_cpu_seconds(self.proc.pid) - cpu_before
        self.assertLess(cpu_delta, 0.25, f'helper spun while PTY write was backpressured ({cpu_delta:.3f}s CPU)')

        # Release the child: it writes >64 KiB + runs tcsetattr(TCSADRAIN) before reading stdin.
        trigger.write_text('go\n')
        got, rem_sent = self.pump_io(payload[sent:], f'DRAINED={line_count} BAD=0'.encode(), 6.0)
        self.assertIn(b'JOB_DONE', got, 'helper deadlocked in write(master) and stopped draining PTY output')
        self.assertIn(b'TCSADRAIN_OK', got, 'child blocked waiting for PTY output to drain')
        self.assertEqual(sent + rem_sent, len(payload), 'not all queued host input reached the shell')
        self.assertIn(f'DRAINED={line_count} BAD=0'.encode(), got, 'queued input was lost or corrupted')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path, help='Path to sm8750-usb-shell.c')
    parser.add_argument('--sanitize', action='store_true', help='Build helper with ASan/UBSan')
    args, remaining = parser.parse_known_args()
    Sm8750UsbShellRelayTest.source_path = args.source.resolve()
    Sm8750UsbShellRelayTest.sanitize = args.sanitize
    suite = unittest.defaultTestLoader.loadTestsFromTestCase(Sm8750UsbShellRelayTest)
    result = unittest.TextTestRunner(verbosity=2).run(suite)
    sys.exit(0 if result.wasSuccessful() else 1)


if __name__ == '__main__':
    main()
