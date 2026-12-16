#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Host tests for the jobs image/project-links.sh keeps disabled in launchd's overrides."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

SCRIPT = Path(__file__).resolve().parents[2] / 'image/project-links.sh'

LAUNCHCTL = r'''#!/bin/sh
printf '%s\n' "$*" >> "$STATE/calls"
case $1 in
print-disabled) printf 'disabled services = {\n'; sed 's/.*/\t"&" => disabled/' "$STATE/overrides"; printf '}\n' ;;
print) exit 113 ;;
esac
'''


def run(listed, applied=None, overrides=()):
    """launchctl calls and the record left after one boot with the image listing LISTED."""
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        (tmp / 'state').mkdir()
        (tmp / 'state/overrides').write_text(''.join(f'{job}\n' for job in overrides))
        (tmp / 'launchctl').write_text(LAUNCHCTL)
        (tmp / 'launchctl').chmod(0o755)
        (tmp / 'defaults').write_text('#!/bin/sh\nexit 1\n')
        (tmp / 'defaults').chmod(0o755)
        (tmp / 'relocated').write_text('')
        (tmp / 'disabled-jobs').write_text(''.join(f'{job}\n' for job in listed))
        if applied is not None:
            (tmp / 'applied').write_text(''.join(f'{job}\n' for job in applied))
        text = SCRIPT.read_text()
        for old, new in [('/bin/launchctl', tmp / 'launchctl'), ('/usr/bin/defaults', tmp / 'defaults'),
                         ('/opt/erhai/share/disabled-jobs', tmp / 'disabled-jobs'),
                         ('/private/var/db/erhai-disabled-jobs', tmp / 'applied'),
                         ('"$root"/usr/local/bin/* "$root"/Applications/*', '')]:
            assert str(old) in text, old
            text = text.replace(str(old), str(new))
        for tool in ('/usr/bin/grep', '/bin/cp', '/bin/mv'):
            text = text.replace(tool, shutil.which(Path(tool).name))
        subprocess.run(['sh', '-c', text, 'project-links', str(tmp / 'relocated')],
                       env={'PATH': '/usr/bin:/bin', 'STATE': str(tmp / 'state')}, capture_output=True)
        return (tmp / 'state/calls').read_text().splitlines(), (tmp / 'applied').read_text().split()


class DisabledJobs(unittest.TestCase):
    def test_a_job_the_list_no_longer_has_is_enabled(self):
        calls, record = run(['a.job'], applied=['a.job', 'dropped.job'], overrides=['a.job', 'dropped.job'])
        self.assertIn('enable system/dropped.job', calls)
        self.assertNotIn('enable system/a.job', calls)
        self.assertEqual(record, ['a.job'])

    def test_jobs_disabled_by_others_stay_disabled(self):
        calls, _ = run(['a.job'], applied=['a.job'], overrides=['a.job', 'com.openssh.sshd'])
        self.assertFalse([c for c in calls if c.startswith('enable ')])

    def test_first_boot_records_the_list(self):
        calls, record = run(['a.job', 'b.job'], overrides=['a.job'])
        self.assertFalse([c for c in calls if c.startswith('enable ')])
        self.assertIn('disable system/b.job', calls)
        self.assertNotIn('disable system/a.job', calls)
        self.assertEqual(record, ['a.job', 'b.job'])


if __name__ == '__main__':
    unittest.main()
