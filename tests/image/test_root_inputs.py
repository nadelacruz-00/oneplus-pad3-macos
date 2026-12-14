#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""System identity: the desktop build rebuilds the system disk when its inputs change and records the identity beside it;
the install bundle takes the recorded value, bound to that disk.img."""
import os
from pathlib import Path
import re
import runpy
import shutil
import sys
import tempfile
import unittest
from unittest.mock import patch

REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO / 'image'))
import root_inputs

DISK_FILES = ('disk.img', 'disk.json', 'scratch-disk.img')
OTHER_FILES = ('project.img', 'scratch-project.img')


class RootInputs(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.desktop = runpy.run_path(str(REPO / 'tools/build-support/desktop.py'))
        self.pack = runpy.run_path(str(REPO / 'tools/installer-pack'))

    def volumes(self):
        """A desktop directory as the volume build leaves it, with recipe stamps for Data and the project image."""
        directory = self.root / 'desktop'
        work = directory / 'volumes'
        work.mkdir(parents=True, exist_ok=True)
        for name in DISK_FILES + OTHER_FILES:
            (work / name).write_bytes(name.encode())
        digests = dict(Data='d' * 64, Project='p' * 64)
        for volume in ('Data', 'Project'):
            (directory / f'{volume.lower()}-recipe.sha256').write_text(digests[volume])
        return directory, work, digests

    def test_changed_inputs_rebuild_the_disk_and_the_bundle_takes_the_recorded_value(self):
        directory, work, digests = self.volumes()
        built = root_inputs.identity(False)
        root_inputs.record(work, built)
        self.desktop['drop_stale'](directory, digests, built)
        self.assertTrue(all((work / name).is_file() for name in DISK_FILES + OTHER_FILES + (root_inputs.STAMP,)))
        # What installer-pack puts in the bundle is the value the build wrote, bound to this disk.img.
        self.assertEqual(self.pack['recorded_inputs'](work / root_inputs.STAMP, work / 'disk.img'), built)
        other = work / 'other.img'
        other.write_bytes(b'other')
        with self.assertRaisesRegex(ValueError, 'describes another file'):
            self.pack['recorded_inputs'](work / root_inputs.STAMP, other)
        # A layout script, an Apple image pin and where the OS cryptex goes are inputs: each change makes the disk stale.
        copy = self.root / 'repo'
        for name in ('pins', 'image', 'boards'):
            shutil.copytree(REPO / name, copy / name, ignore=shutil.ignore_patterns('__pycache__'))
        with patch.object(root_inputs, 'REPO', copy):
            self.assertEqual(root_inputs.identity(False), built)
            script = copy / 'image/system-cryptex.sh'
            script.write_text(script.read_text() + 'true\n')
            changed_script = root_inputs.identity(False)
            script.write_text((REPO / 'image/system-cryptex.sh').read_text())
            lock = copy / 'pins/apple.lock.toml'
            pin = re.search(r'plain_sha256 = "([0-9a-f]{64})"', lock.read_text())[1]
            lock.write_text(lock.read_text().replace(pin, '0' * 64))
            changed_pin = root_inputs.identity(False)
            lock.write_text((REPO / 'pins/apple.lock.toml').read_text())
            # What fills the Data volume, and the program that writes into volumes on this host, are not.
            data = copy / 'image/data-template.sh'
            data.write_text(data.read_text() + 'true\n')
            vm = copy / 'image/apfs_vm.py'
            vm.write_text(vm.read_text() + '\n')
            self.assertEqual(root_inputs.identity(False), built)
        changed_cryptex = root_inputs.identity(True)
        self.assertEqual(len({built, changed_script, changed_pin, changed_cryptex}), 4)
        for changed in (changed_script, changed_pin, changed_cryptex):
            directory, work, digests = self.volumes()
            root_inputs.record(work, built)
            self.desktop['drop_stale'](directory, digests, changed)
            self.assertFalse(any((work / name).exists() for name in DISK_FILES + (root_inputs.STAMP,)))
            self.assertTrue(all((work / name).is_file() for name in OTHER_FILES))
        # A changed Data recipe rebuilds the disk too (its Data volume is filled when the disk is made).
        directory, work, digests = self.volumes()
        root_inputs.record(work, built)
        self.desktop['drop_stale'](directory, dict(digests, Data='e' * 64), built)
        self.assertFalse((work / 'disk.img').exists())
        # A volume directory without the record has no identity: its disk is rebuilt, and a bundle refuses it.
        directory, work, digests = self.volumes()
        self.desktop['drop_stale'](directory, digests, built)
        self.assertFalse((work / 'disk.img').exists())
        with self.assertRaisesRegex(ValueError, 'No root-inputs.json beside disk.img'):
            self.pack['recorded_inputs'](work / root_inputs.STAMP, work / 'disk.img')

    def test_a_rewritten_disk_no_longer_matches_its_record(self):
        directory, work, digests = self.volumes()
        root_inputs.record(work, root_inputs.identity(False))
        disk = work / 'disk.img'
        disk.write_bytes(b'rewritten')
        os.utime(disk, ns=(1, 1))
        with self.assertRaisesRegex(ValueError, 'describes another file'):
            self.pack['recorded_inputs'](work / root_inputs.STAMP, disk)


if __name__ == '__main__':
    unittest.main()
