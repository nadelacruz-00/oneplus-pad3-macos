#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""erhai-update against a server on this host, with the programs only macOS has answered for."""
import hashlib
import http.server
import json
import os
from pathlib import Path
import re
import runpy
import shutil
import subprocess
import tempfile
import threading
import unittest
import zipfile

REPO = Path(__file__).resolve().parents[2]
UTILITIES = runpy.run_path(str(REPO / 'tools/build-support/utilities.py'))
KERNEL = b'kernel collection ' * 20000
PROGRAMS = {
    'id': 'echo ${FAKE_UID:-0}',
    'pmset': '''printf "Now drawing from '%s'\\n -InternalBattery-0 (id=1)\\t%s%%; discharging; 3:10 remaining\\n" '''
             '''"${FAKE_SOURCE:-Battery Power}" "${FAKE_CHARGE:-80}"''',
    'sw_vers': '[ "$1" = -productVersion ] && echo 27.3.1 || echo ${FAKE_BUILD:-26C91}',
    'scutil': 'printf "<dictionary> {\\n  HTTPSEnable : ${FAKE_PROXY:-0}\\n  HTTPSPort : 7890\\n  HTTPSProxy : 10.0.0.9\\n}\\n"',
    'caffeinate': ':',
    'sleep': ':',
}


def sha(data):
    return hashlib.sha256(data).hexdigest()


class Handler(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        server = self.server
        server.asked.append((self.path, self.headers.get('Range')))
        if self.path in server.silent:
            server.silent.remove(self.path)
            return server.closing.wait()
        data = server.files.get(self.path)
        if data is None:
            return self.send_error(404)
        start, end = 0, len(data)
        if wanted := re.fullmatch(r'bytes=(\d+)-(\d*)', self.headers.get('Range', '')):
            start, end = int(wanted[1]), min(end, int(wanted[2] or end) + 1)
            if start >= len(data):
                return self.send_error(416)
        self.send_response(206 if wanted else 200)
        if wanted:
            self.send_header('Content-Range', f'bytes {start}-{end - 1}/{len(data)}')
        self.send_header('Content-Length', str(end - start))
        self.end_headers()
        probe = self.headers.get('Range') == 'bytes=0-1048575'
        self.wfile.write(data[start:end] if probe else data[start:end][:server.cuts.pop(self.path, None)])

    def log_message(self, *args):
        pass


class ErhaiUpdate(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.dir = Path(temp.name)
        server = self.server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Handler)
        server.silent, server.closing = set(), threading.Event()   # SILENT: what is asked for in vain, once
        self.addCleanup(server.server_close)
        self.addCleanup(server.shutdown)
        self.addCleanup(server.closing.set)
        threading.Thread(target=server.serve_forever, daemon=True).start()
        server.files, server.asked, server.cuts = {}, [], {}   # CUTS: the bytes after which a connection goes, once
        self.url = f'http://127.0.0.1:{server.server_port}'
        self.package = self.dir / 'db/erhai-update'
        self.package.parent.mkdir()
        programs = self.dir / 'programs'
        programs.mkdir()
        for name, body in PROGRAMS.items():
            (programs / name).write_text(f'#!/bin/sh\n{body}\n')
            (programs / name).chmod(0o755)
        text = UTILITIES['update_script']([self.url + '/mirror/'])
        for macos, here in (('PATH=', f'PATH={programs}:{Path(shutil.which("jq")).parent}:'),
                            ('PACKAGE=/private/var/db', f'PACKAGE={self.dir}/db'), ('RELEASES=https://github.com', f'RELEASES={self.url}')):
            self.assertEqual(text.count('\n' + macos), 1)
            text = text.replace('\n' + macos, '\n' + here)
        self.script = self.dir / 'erhai-update'
        self.script.write_text(text)
        self.release('1.3.0')

    def path(self, name, version='1.3.0', mirror=False):
        path = f'/yzddmr6/onepluspad-2pro-macos/releases/download/v{version}/{name}'
        return f'/mirror/{self.url}{path}' if mirror else path

    def release(self, version, **changed):
        """VERSION on the server, with the files CHANGED; what its package holds."""
        member = self.dir / 'member.zip'
        with zipfile.ZipFile(member, 'w', zipfile.ZIP_DEFLATED) as archive:
            archive.writestr('kernelcache.x', KERNEL)
            stored = archive.infolist()[0].compress_size
            archive.writestr('next', b'the next member' * 9000)
        self.server.files['/apple.ipsw'] = b'before' + member.read_bytes()
        archives = {f'erhai-prebuilt-{name}.tar.zst': f'{name} of {version}'.encode() * 999 for name in ('boot', 'kernel')}
        manifest = json.dumps(dict(
            version=version, macos='27.3.1 (26C91)', archives={n: dict(filename=n, bytes=len(d)) for n, d in archives.items()},
            kernelcache=dict(file='kernelcache.x', url=self.url + '/apple.ipsw', start=6, length=30 + 13 + 65535 + stored,
                             sha256=sha(KERNEL)))).encode()
        files = {**archives, 'prebuilt-manifest.json': manifest, 'installer.img': b'installer ' + version.encode() * 300000}
        files['PREBUILT-SHA256SUMS'] = ''.join(f'{sha(data)}  {name}\n' for name, data in files.items()).encode()
        for name, data in {**files, **changed}.items():
            self.server.files[self.path(name, version)] = data
            self.server.files[self.path(name, version, mirror=True)] = data
        return {**files, 'kernelcache.x': KERNEL}

    def run_script(self, *args, **env):
        self.server.asked.clear()
        return subprocess.run(['sh', self.script, *(args or ('1.3.0',))], capture_output=True, text=True, timeout=60,
                              env=dict(os.environ, **env))

    def held(self):
        return {path.name: path.read_bytes() for path in self.package.iterdir()} if self.package.is_dir() else {}

    def check_package(self, files):
        held = self.held()
        self.assertEqual(int(held.pop('bytes')), (96 << 20) + (sum(
            len(d) for n, d in files.items() if n.endswith('.zst')) + json.loads(files['prebuilt-manifest.json'])['kernelcache']['length']
            if 'kernelcache.x' in files else 0))
        self.assertEqual(held, files)
        self.assertEqual(self.package.stat().st_mode & 0o777, 0o755)
        self.assertEqual({path.stat().st_mode & 0o777 for path in self.package.iterdir()}, {0o644})

    def asked(self, name):
        return [(path.startswith('/mirror/'), at) for path, at in self.server.asked if path.endswith(name) and at != 'bytes=0-1048575']

    def test_the_package_is_whole_and_a_second_run_downloads_nothing_again(self):
        files = self.release('1.3.0')
        done = self.run_script()
        self.assertEqual(done.returncode, 0, done.stderr)
        self.assertIn('ready', done.stdout)
        self.check_package(files)
        self.assertEqual(self.run_script().returncode, 0)
        self.assertEqual([path for path, at in self.server.asked if at != 'bytes=0-1048575'], [self.path('PREBUILT-SHA256SUMS')])
        self.check_package(files)

    def test_another_release_starts_afresh(self):
        self.run_script()
        self.release('1.3.0')
        files = self.release('1.4.0')
        self.assertEqual(self.run_script('1.4.0').returncode, 0)
        self.check_package(files)

    def test_an_update_to_another_macos_only_takes_the_installation_environment(self):
        files = self.release('1.3.0')
        self.assertEqual(self.run_script(FAKE_BUILD='26A1').returncode, 0)
        self.check_package({name: files[name] for name in ('installer.img', 'prebuilt-manifest.json', 'PREBUILT-SHA256SUMS')})

    def test_a_lost_connection_is_taken_up_where_it_stopped(self):
        self.server.cuts[self.path('installer.img')] = 1000
        self.assertEqual(self.run_script().returncode, 0)
        self.assertEqual(self.asked('installer.img'), [(False, None), (False, 'bytes=1000-')])
        (self.package / 'installer.img').rename(self.package / 'installer.img.part')   # stopped before the rename
        self.assertEqual(self.run_script().returncode, 0)
        self.check_package(self.release('1.3.0'))

    def test_what_is_damaged_is_never_kept(self):
        for name in ('installer.img', 'prebuilt-manifest.json', 'erhai-prebuilt-boot.tar.zst', 'kernelcache.x'):
            with self.subTest(name=name):
                shutil.rmtree(self.package, ignore_errors=True)
                self.release('1.3.0', **{name: b'damaged'})
                if name == 'kernelcache.x':
                    self.server.files['/apple.ipsw'] = bytes(200000)
                done = self.run_script()
                self.assertEqual(done.returncode, 1)
                self.assertRegex(done.stderr, f'erhai-update: (cannot download {name}|{name} is damaged)\n$')
                self.assertNotEqual(self.held().get(name), b'damaged')

    def test_mirrors_are_asked_only_with_leave_and_never_for_the_digests(self):
        self.assertEqual(self.run_script().returncode, 0)
        self.assertFalse([path for path, _ in self.server.asked if path.startswith('/mirror/')])
        shutil.rmtree(self.package)
        del self.server.files[self.path('installer.img')]   # GitHub brings nothing of it
        self.assertEqual(self.run_script('1.3.0', '--relays').returncode, 0)
        self.check_package({**self.release('1.3.0'), 'relays': b''})
        self.assertIn((True, None), self.asked('installer.img'))
        self.assertEqual({mirror for mirror, _ in self.asked('PREBUILT-SHA256SUMS')}, {False})
        self.server.files[self.path('installer.img', mirror=True)] = b'planted'
        self.assertEqual(self.run_script('1.3.0', '--relays').returncode, 0)
        self.assertEqual(self.run_script().returncode, 0)   # leave given once is not given for the next
        self.assertNotIn('relays', self.held())

    def test_the_user_s_curlrc_is_not_read(self):
        planted = self.dir / 'planted'
        (self.dir / '.curlrc').write_text(f'url = "{self.url}/planted"\noutput = "{planted}"\n')
        self.server.files['/planted'] = b'planted'
        done = self.run_script(HOME=str(self.dir), CURL_HOME=str(self.dir))
        self.assertEqual(done.returncode, 0, done.stderr)
        self.check_package(self.release('1.3.0'))
        self.assertNotIn('/planted', [path for path, _ in self.server.asked])
        self.assertFalse(planted.exists())

    def test_a_server_that_says_nothing_is_asked_again(self):
        text = self.script.read_text()
        self.assertEqual(text.count('--speed-time 30'), 2)
        self.script.write_text(text.replace('--speed-time 30', '--speed-time 1'))
        for path in (self.path('PREBUILT-SHA256SUMS'), '/apple.ipsw', self.path('prebuilt-manifest.json')):
            with self.subTest(path=path):
                shutil.rmtree(self.package, ignore_errors=True)
                self.server.silent = {path}
                self.assertEqual(self.run_script().returncode, 0)
                self.assertFalse(self.server.silent)
                self.check_package(self.release('1.3.0'))

    def test_what_it_refuses_changes_nothing(self):
        for args, env, reason in (((), {}, None), (('1.3.0',), dict(FAKE_UID='501'), 'root'), (('../x',), {}, 'usage'),
                                  (('1.3.0', '--url=x'), {}, 'unknown option'), (('9.9.9',), {}, 'does not bring version 9.9.9'),
                                  (('1.3.0',), dict(FAKE_CHARGE='34'), 'battery at 34%')):
            if reason:
                with self.subTest(reason=reason):
                    done = self.run_script(*args, **env)
                    self.assertEqual(done.returncode, 1)
                    self.assertIn(reason, done.stderr)
                    self.assertEqual(self.held(), {})
        self.assertEqual(self.run_script(FAKE_CHARGE='35').returncode, 0)
        self.assertEqual(self.run_script(FAKE_CHARGE='5', FAKE_SOURCE='AC Power').returncode, 0)

    def test_it_goes_through_the_proxy_of_the_system(self):
        curl = self.dir / 'programs/curl'
        curl.write_text('#!/bin/sh\necho "proxy $https_proxy" >&2; exit 7\n')
        curl.chmod(0o755)
        self.assertIn('proxy http://10.0.0.9:7890\n', self.run_script(FAKE_PROXY='1').stderr)
        self.assertIn('proxy \n', self.run_script(https_proxy='').stderr)

    def test_the_list_of_mirrors_is_the_installer_s(self):
        relays = runpy.run_path(str(REPO / 'tools/build-support/tablet.py'))['RELAYS']
        self.assertIn(f"\nRELAYS='{' '.join(relays)}'", UTILITIES['update_script']())


if __name__ == '__main__':
    unittest.main()
