#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Host tests for the NVRAM and computer name persistence daemon."""
from pathlib import Path
import plistlib
import shutil
import subprocess
import tempfile
import unittest

REPO = Path(__file__).resolve().parents[2]
SCRIPT = REPO / 'image/erhai-persist.sh'
STUB_MAC = '02aabbccdd00'
STUB_SUFFIX = STUB_MAC[8:12].upper()

STUBS = {
    'scutil': r'''#!/bin/sh
state="$STUB_STATE"
case "$1" in
--get)
    case "$STUB_SCUTIL_MODE" in
    broken) echo "scutil: SCPreferencesCreate() failed: no such file" >&2; exit 1 ;;
    esac
    if [ -f "$state/$2" ]; then cat "$state/$2"; exit 0; fi
    if [ "$STUB_SCUTIL_MODE" = notset-stdout ]; then echo "$2: not set"; else echo "$2: not set" >&2; fi
    exit 1 ;;
--set)
    printf '%s' "$3" > "$state/$2"
    printf 'set %s=%s\n' "$2" "$3" >> "$state/calls"
    exit 0 ;;
esac
exit 2
''',
    'ioreg': r'''#!/bin/sh
case "$*" in
*"-n product "*) printf '+-o product  <class IOService>\n    {\n      "product-name" = <"%s">\n      "udid-version" = <02000000>\n    }\n' "$STUB_PRODUCT" ;;
*IODeviceTree*) printf '  | {\n  |   "mac-address-wifi0" = <%s>\n  | }\n' "$STUB_MAC" ;;
*) printf '  "IOPlatformUUID" = "0123ABCD-0000-0000-0000-000000000000"\n' ;;
esac
''',
    'nvram': r'''#!/bin/sh
case "$1" in
-p) printf 'SystemAudioVolume\t%%40\nboot-args\tx\n' ;;
-f) exit 0 ;;
esac
''',
    'sysctl': '#!/bin/sh\necho 11111111-2222-3333-4444-555555555555\n',
    'sleep': '#!/bin/sh\nkill -TERM $PPID\nexit 0\n',
}

HOST_TOOLS = (
    '/bin/mkdir', '/bin/chmod', '/bin/cat', '/bin/rm', '/bin/mv',
    '/usr/bin/awk', '/usr/bin/sed', '/usr/bin/cut', '/usr/bin/tr',
    '/usr/bin/head', '/usr/bin/touch', '/usr/bin/cmp', '/usr/bin/printf',
)


def rewrite_script(stub, root):
    mapping = [
        ('/usr/sbin/scutil', f'{stub}/scutil'),
        ('/usr/sbin/ioreg', f'{stub}/ioreg'),
        ('/usr/sbin/nvram', f'{stub}/nvram'),
        ('/usr/sbin/sysctl', f'{stub}/sysctl'),
        ('/bin/sleep', f'{stub}/sleep'),
        ('/private/var/db/erhai-persist', f'{root}/db/erhai-persist'),
        ('/private/var/db/erhai-clock', f'{root}/db/erhai-clock'),
    ]
    for path in HOST_TOOLS:
        if not Path(path).exists():
            resolved = shutil.which(Path(path).name)
            if resolved:
                mapping.append((path, resolved))
    text = SCRIPT.read_text(encoding='utf-8')
    for old, new in mapping:
        text = text.replace(old, new)
    return text


def run_case(name, marked=False, mode='normal', product='OnePlus Pad 2 Pro'):
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        stub, root, state = tmp / 'stub', tmp / 'root', tmp / 'state'
        for p in (stub, root / 'db', state):
            p.mkdir(parents=True)
        for cmd, body in STUBS.items():
            (stub / cmd).write_text(body, encoding='utf-8')
            (stub / cmd).chmod(0o755)
        if name is not None:
            (state / 'ComputerName').write_text(name, encoding='utf-8')
            (state / 'LocalHostName').write_text('before', encoding='utf-8')
        if marked:
            (root / 'db/erhai-persist').mkdir(mode=0o700)
            (root / 'db/erhai-persist/named').touch()
        (tmp / 'persist.sh').write_text(rewrite_script(stub, root), encoding='utf-8')
        env = {
            'PATH': '/usr/bin:/bin:/usr/sbin:/sbin',
            'LC_ALL': 'C',
            'STUB_STATE': str(state),
            'STUB_MAC': STUB_MAC,
            'STUB_PRODUCT': product,
            'STUB_SCUTIL_MODE': mode,
        }
        proc = subprocess.run(['/bin/sh', str(tmp / 'persist.sh')], env=env,
                              capture_output=True, text=True, timeout=30)
        calls = (state / 'calls').read_text(encoding='utf-8').splitlines() if (state / 'calls').exists() else []
        final = (state / 'ComputerName').read_text(encoding='utf-8') if (state / 'ComputerName').exists() else None
        named = (root / 'db/erhai-persist/named').exists()
        return proc.returncode, calls, final, named


class PersistComputerName(unittest.TestCase):
    def test_replaces_unset_and_default_names(self):
        cases = [
            ('unset-stderr', None, 'normal'),
            ('unset-stdout', None, 'notset-stdout'),
            ('empty', '', 'normal'),
            ('whitespace', '   ', 'normal'),
            ('model-mac', 'Mac', 'normal'),
            ('model-air', 'MacBook Air', 'normal'),
            ('conflict-suffix', 'Mac (2)', 'normal'),
            ('setup-typographic-apostrophe', 'erhai\u2019s Mac', 'normal'),
            ('setup-ascii-apostrophe', "erhai's MacBook Pro", 'normal'),
            ('setup-conflict-suffix', "erhai's MacBook Pro (3)", 'normal'),
            ('localhost', 'localhost', 'normal'),
        ]
        want_name = f'OnePlus Pad 2 Pro ({STUB_SUFFIX})'
        want_calls = [
            f'set ComputerName={want_name}',
            f'set LocalHostName=OnePlus-Pad-2-Pro-{STUB_SUFFIX}',
        ]
        for label, before, mode in cases:
            with self.subTest(label):
                rc, calls, final, named = run_case(before, marked=False, mode=mode)
                self.assertEqual(rc, 0)
                self.assertEqual(calls, want_calls)
                self.assertEqual(final, want_name)
                self.assertTrue(named)

    def test_preserves_user_chosen_names_and_marks_done(self):
        for before in (
            'OnePlus Pad 2 Pro',
            'OnePlus Pad 2 Pro (2)',
            'Studio Tablet',
            "Bob's Machine",
            'Mac Studio Desk',
            'unreadable',
        ):
            with self.subTest(before):
                rc, calls, final, named = run_case(before, marked=False)
                self.assertEqual(rc, 0)
                self.assertEqual(calls, [])
                self.assertEqual(final, before)
                self.assertTrue(named)

    def test_existing_marker_never_renames(self):
        for before in ('Mac', None):
            with self.subTest(before=before):
                rc, calls, final, named = run_case(before, marked=True)
                self.assertEqual(rc, 0)
                self.assertEqual(calls, [])
                self.assertEqual(final, before)
                self.assertTrue(named)

    def test_the_name_is_the_board_s_product(self):
        self.assertEqual(run_case('Mac', product='OnePlus 13')[1],
                         [f'set ComputerName=OnePlus 13 ({STUB_SUFFIX})', f'set LocalHostName=OnePlus-13-{STUB_SUFFIX}'])
        self.assertEqual(run_case('Mac', product='')[1:], ([], 'Mac', False))

    def test_scutil_failure_neither_renames_nor_marks(self):
        rc, calls, final, named = run_case(None, marked=False, mode='broken')
        self.assertEqual(rc, 0)
        self.assertEqual(calls, [])
        self.assertIsNone(final)
        self.assertFalse(named)


class PersistNvram(unittest.TestCase):
    old = 'setting\tbefore\n'
    baseline = 'loader\tdefault\n'

    def run_daemon(self, root, dump, status, new_boot=False, missing_baseline=False):
        db = root / 'db/erhai-persist'
        db.mkdir(parents=True)
        (db / 'named').touch()
        (db / 'session').write_text('old-boot\n' if new_boot else 'this-boot\n')
        if not missing_baseline:
            (db / 'nvram-boot.txt').write_text(self.baseline)
        (db / 'nvram.txt').write_text(self.old)
        (root / 'original-snapshot').hardlink_to(db / 'nvram.txt')
        (root / 'dump').write_text(dump)
        stubs = {
            'sysctl': 'echo this-boot',
            'nvram': 'if [ "$1" = -f ]; then touch restored; exit 0; fi\n'
                     f'cat dump\nexit {status}',
            # Observe the periodic save, then make the signal save start from a known file.
            'sleep': 'cp db/erhai-persist/nvram.txt polled\n'
                     'cp initial db/erhai-persist/nvram.txt\nkill -TERM "$PPID"',
        }
        (root / 'initial').write_text(self.old)
        for name, body in stubs.items():
            cmd = root / name
            cmd.write_text('#!/bin/sh\n' + body + '\n')
            cmd.chmod(0o755)
        script = root / 'persist.sh'
        script.write_text(rewrite_script(root, root))
        return subprocess.run(['/bin/sh', str(script)], cwd=root, capture_output=True,
                              text=True, timeout=10)

    def test_periodic_and_signal_save(self):
        for name, dump, status, expected in (
            ('updated', 'loader\tdefault\nsetting\t\n', 0, 'setting\t\n'),
            ('unchanged', self.old, 0, self.old),
            ('partial error', 'setting\tpartial\n', 1, self.old),
            ('read error', '', 1, self.old),
            ('empty dump', '', 0, self.old),
            ('no valid records', 'malformed\n\tvalue\n', 0, self.old),
            ('all excluded', self.baseline, 0, ''),
        ):
            with self.subTest(name), tempfile.TemporaryDirectory() as tmp:
                root = Path(tmp)
                proc = self.run_daemon(root, dump, status)
                self.assertEqual(proc.returncode, 0, proc.stderr)
                self.assertEqual((root / 'polled').read_text(), expected)
                saved = root / 'db/erhai-persist/nvram.txt'
                self.assertEqual(saved.read_text(), expected)
                self.assertEqual(saved.samefile(root / 'original-snapshot'), expected == self.old)

    def test_unreadable_baseline_keeps_snapshot(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            proc = self.run_daemon(root, 'setting\tchanged\n', 0, missing_baseline=True)
            self.assertIn('could not save NVRAM', proc.stdout)
            self.assertEqual((root / 'polled').read_text(), self.old)
            self.assertTrue((root / 'db/erhai-persist/nvram.txt').samefile(root / 'original-snapshot'))

    def test_failed_boot_read_preserves_state_for_retry(self):
        for dump, status in (('setting\tpartial\n', 1), ('', 0)):
            with self.subTest(status=status), tempfile.TemporaryDirectory() as tmp:
                root = Path(tmp)
                proc = self.run_daemon(root, dump, status, new_boot=True)
                db = root / 'db/erhai-persist'
                self.assertNotEqual(proc.returncode, 0)
                self.assertEqual((db / 'nvram-boot.txt').read_text(), self.baseline)
                self.assertEqual((db / 'nvram.txt').read_text(), self.old)
                self.assertEqual((db / 'session').read_text(), 'old-boot\n')
                self.assertFalse((root / 'restored').exists())

    def test_launch_daemon_does_not_bind_stdio_to_dev_console(self):
        plist = plistlib.loads(SCRIPT.with_name('org.erhai.persist.plist').read_bytes())
        self.assertNotEqual(plist.get('StandardOutPath'), '/dev/console')
        self.assertNotEqual(plist.get('StandardErrorPath'), '/dev/console')


if __name__ == '__main__':
    unittest.main()
