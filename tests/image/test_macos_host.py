# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Tests for host deb extraction, Data account seeding, boot publication rollback, and Linux-only guard."""
import io
import lzma
from pathlib import Path
import plistlib
import runpy
import shutil
import subprocess
import sys
import tarfile
import tempfile
import unittest
from unittest import mock

REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO / 'image'))
sys.path.insert(0, str(REPO / 'tools'))
sys.path.insert(0, str(REPO / 'tools/build-support'))


def _make_ar(members):
    buf = bytearray(b'!<arch>\n')
    for name, data in members:
        header = (f'{name:<16}{0:<12}{0:<6}{0:<6}{100644:<8}{len(data):<10}`\n').encode('ascii')
        assert len(header) == 60
        buf += header + data
        if len(data) & 1:
            buf += b'\n'
    return bytes(buf)


class DebExtractTest(unittest.TestCase):
    def test_dpkg_extracts_directly_when_available(self):
        import deb_extract
        with tempfile.TemporaryDirectory() as tmp, \
             mock.patch.object(shutil, 'which', return_value='/usr/bin/dpkg-deb'), \
             mock.patch.object(subprocess, 'run') as run:
            root = Path(tmp)
            deb_extract.extract(root / 'fixture.deb', root)
            run.assert_called_once_with(['/usr/bin/dpkg-deb', '-x', root / 'fixture.deb', root], check=True)

    def test_extracts_ar_deb_without_dpkg_deb(self):
        import deb_extract
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            tar_buf = io.BytesIO()
            with tarfile.open(fileobj=tar_buf, mode='w') as tar:
                payload = b'erhai-deb-test\n'
                info = tarfile.TarInfo('usr/share/erhai/test.txt')
                info.size = len(payload)
                info.mode = 0o644
                tar.addfile(info, io.BytesIO(payload))
            data_xz = lzma.compress(tar_buf.getvalue())
            deb = tmp / 'sample.deb'
            deb.write_bytes(_make_ar([
                ('debian-binary', b'2.0\n'),
                ('control.tar.xz', lzma.compress(b'')),
                ('data.tar.xz', data_xz),
            ]))
            dest = tmp / 'out'
            with mock.patch.object(deb_extract.shutil, 'which', return_value=None):
                deb_extract.extract(deb, dest)
            self.assertEqual((dest / 'usr/share/erhai/test.txt').read_bytes(), b'erhai-deb-test\n')


class BuildBoundariesTest(unittest.TestCase):
    def test_seed_joins_the_data_template_accounts_and_refuses_a_taken_one(self):
        import seed_settings as seed
        originals = {seed.STAFF: plistlib.dumps(dict(name=['staff'], gid=['20'])),
                     seed.ADMIN: plistlib.dumps(dict(name=['admin'], gid=['80'], users=['root']))}
        seeded = {path: data for path, data, _, _, _ in seed.files({'user': 'alice', 'password': 'pw'}, originals)}
        self.assertEqual(plistlib.loads(seeded[seed.USERS + '/alice.plist'])['uid'], ['501'])
        self.assertEqual(plistlib.loads(seeded[seed.ADMIN])['users'], ['root', 'alice'])
        self.assertEqual(plistlib.loads(seeded[seed.STAFF])['gid'], ['20'])
        for name, uid in [('alice', '502'), ('someone', '501')]:
            originals[seed.USERS + '/existing.plist'] = plistlib.dumps(dict(name=[name], uid=[uid]))
            with self.assertRaisesRegex(ValueError, 'user name alice or UID 501 already present'):
                list(seed.files({'user': 'alice', 'password': 'pw'}, originals))

    def test_failed_boot_rename_restores_published_payload(self):
        publish = runpy.run_path(str(REPO / 'tools/build'))['publish_boot']
        with tempfile.TemporaryDirectory() as folder, mock.patch.object(sys, 'platform', 'linux'):
            out = Path(folder)
            (out / 'boot-inputs').mkdir()
            stage = out / 'stage'
            stage.mkdir()
            payload = out / 'BOOT.BIN'
            payload.write_bytes(b'previous payload')
            boot = out / 'boot.img'
            boot.write_bytes(b'previous boot')
            (stage / 'BOOT.BIN').write_bytes(b'candidate payload')
            with self.assertRaises(FileNotFoundError):
                publish(stage, out, boot.name, esp=True)
            self.assertEqual(payload.read_bytes(), b'previous payload')
            self.assertEqual(boot.read_bytes(), b'previous boot')

    def test_tools_build_rejects_non_linux_host(self):
        build = runpy.run_path(str(REPO / 'tools/build'))
        with mock.patch.object(sys, 'platform', 'darwin'), \
             mock.patch.object(sys, 'argv', ['tools/build', 'stage0', '--inputs', '/tmp/i', '--output', '/tmp/o']), \
             mock.patch.object(sys, 'stderr', io.StringIO()) as err, \
             self.assertRaises(SystemExit) as exc:
            build['main']()
        self.assertNotEqual(exc.exception.code, 0)
        self.assertIn('x86_64 Linux', err.getvalue())


if __name__ == '__main__':
    unittest.main()
