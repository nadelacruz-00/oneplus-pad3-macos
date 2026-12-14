#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Tests for tools/pr-check --plan, template design-issue line and oversized-change gate."""
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

REPO = Path(__file__).resolve().parents[2]
PR_CHECK = REPO / 'tools/pr-check'

COMPLETE_PLAN = """## 1. What is the gap, and is it worth closing?
Users lose native extended BLE advertising because bluetoothd disables BT-spec sets.

## 2. Where does the gap begin?
Stock bluetoothd caches LEHardwareModel before 0xfc79 and the shim reports BCM4355.

## 3. What is the least mechanism needed?
Update boot-args and chip ID in ErhaiBtHciShim.h instead of emulating VSCs.

## 4. How do we know it works?
Host unit test for the shim plus live bluetoothd log confirming native 0x2035..0x203d.
"""

CHINESE_PLAN = """### 差异是什么、值不值得
用户态控制更新在并发调用下可能出现状态乱序。

### 差异从哪里开始
IOUserClient 默认读锁允许并发进入控制更新路径。

### 最少要多少
只串行化控制状态与传输更新，不在锁内发 Mach 消息。

### 怎么知道成了
主机单元测试覆盖状态快照与端口交换顺序。
"""

MISSING_Q3_PLAN = """## 1. Gap
Users lose hardware feature X.

## 2. Origin
The register is never programmed in driver Y.

## 4. Verification
Host test verifies the register sequence.
"""

EMPTY_Q2_PLAN = """## 1. Gap
Users lose hardware feature X.

## 2. Origin
<!-- fill later -->

## 3. Least mechanism
Write the missing register once in init.

## 4. Verification
Host test checks the register write.
"""


def run_git(repo, *args):
    subprocess.run(['git', '-C', repo, *args], check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)


def init_sample_repo(tmp):
    repo = Path(tmp)
    run_git(repo, 'init', '-q', '-b', 'main')
    run_git(repo, 'config', 'user.name', 'Test User')
    run_git(repo, 'config', 'user.email', 'test@example.invalid')
    (repo / '.github').mkdir()
    (repo / 'docs').mkdir()
    shutil.copy2(REPO / 'CONTRIBUTING.en.md', repo / 'CONTRIBUTING.en.md')
    shutil.copy2(REPO / 'docs/contributing-examples.en.md', repo / 'docs/contributing-examples.en.md')
    shutil.copy2(REPO / '.github/pull_request_template.md', repo / '.github/pull_request_template.md')
    shutil.copy2(REPO / '.github/review-prompt.md', repo / '.github/review-prompt.md')
    (repo / 'pins').mkdir()
    (repo / 'pins/empty.toml').write_text('# SPDX-License-Identifier: BSD-2-Clause-Patent\n', encoding='utf-8')
    run_git(repo, 'add', '.')
    run_git(repo, 'commit', '-q', '-m', 'base: initial fixture')
    return repo


def run_entry(repo, *commands):
    """tests/host-tests.toml with one test running the commands, as the run entry of the tests they name."""
    (repo / 'tests').mkdir(exist_ok=True)
    run = '\\n'.join(commands)
    (repo / 'tests/host-tests.toml').write_text('# SPDX-License-Identifier: BSD-2-Clause-Patent\n'
                                                f'[[test]]\nname = "fixture"\npaths = ["drivers/"]\nrun = "{run}"\n',
                                                encoding='utf-8')


def make_pr_body(design_line):
    prefix = f'{design_line}\n\n' if design_line is not None else ''
    return (prefix +
            '## 现象与根因 / Symptom and root cause\n\nObserved gap and root cause.\n\n'
            '## 改动 / Change\n\nMinimal change at the origin layer.\n\n'
            '## 自审 / Self-review\n\nACCEPT in a fresh session.\n\n'
            '## 验证 / Validation\n\nUnit tests pass.\n\n'
            '## AI 协助 / AI assistance\n\nnone\n\n'
            '## 来源与许可 / Sources and licensing\n\nnone\n')


class PrCheckTests(unittest.TestCase):
    def run_check(self, cwd, *args):
        return subprocess.run([sys.executable, str(PR_CHECK), *args], cwd=cwd,
                              stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)

    def test_plan_passes_when_four_questions_answered(self):
        with tempfile.TemporaryDirectory() as tmp:
            for name, text in (('en.md', COMPLETE_PLAN), ('zh.md', CHINESE_PLAN)):
                plan = Path(tmp) / name
                plan.write_text(text, encoding='utf-8')
                res = self.run_check(REPO, '--plan', str(plan))
                self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
                self.assertIn('## Before writing code', res.stdout)
                self.assertIn('## Examples', res.stdout)
                self.assertIn('PROCEED, REVISE or OPEN DESIGN ISSUE', res.stdout)
                self.assertIn('## Plan', res.stdout)

    def test_plan_fails_when_question_missing_or_empty(self):
        with tempfile.TemporaryDirectory() as tmp:
            missing = Path(tmp) / 'missing.md'
            missing.write_text(MISSING_Q3_PLAN, encoding='utf-8')
            res = self.run_check(REPO, '--plan', str(missing))
            self.assertEqual(res.returncode, 1)
            self.assertIn('FAIL plan Q3 (least mechanism)', res.stdout)

            empty = Path(tmp) / 'empty.md'
            empty.write_text(EMPTY_Q2_PLAN, encoding='utf-8')
            res = self.run_check(REPO, '--plan', str(empty))
            self.assertEqual(res.returncode, 1)
            self.assertIn('FAIL plan Q2 (origin & layer)', res.stdout)

    def test_template_design_line_and_oversized_gate(self):
        with tempfile.TemporaryDirectory() as tmp:
            repo = init_sample_repo(tmp)
            run_git(repo, 'checkout', '-q', '-b', 'feat')
            # Touch 3 modules so the change exceeds the 2-module threshold.
            for mod in ('mod/a', 'mod/b', 'mod/c'):
                d = repo / mod
                d.mkdir(parents=True)
                (d / 'item.txt').write_text('# SPDX-License-Identifier: BSD-2-Clause-Patent\nok\n', encoding='utf-8')
            run_git(repo, 'add', '.')
            run_git(repo, 'commit', '-q', '-m', 'mod: add fixture files across three modules',
                    '-m', 'Exercise the oversized-change design-issue gate.')

            body = Path(tmp) / 'body.md'
            body.write_text(make_pr_body(None), encoding='utf-8')
            res = self.run_check(repo, '--base', 'main', '--pr-body', str(body), '--no-tests')
            self.assertEqual(res.returncode, 1)
            self.assertIn('FAIL template 设计 issue / Design issue', res.stdout)
            self.assertIn('FAIL size ', res.stdout)

            body.write_text(make_pr_body('设计 issue / Design issue: <!-- empty -->'), encoding='utf-8')
            res = self.run_check(repo, '--base', 'main', '--pr-body', str(body), '--no-tests')
            self.assertEqual(res.returncode, 1)
            self.assertIn('FAIL template 设计 issue / Design issue', res.stdout)
            self.assertIn('FAIL size ', res.stdout)

            body.write_text(make_pr_body('设计 issue / Design issue: N/A'), encoding='utf-8')
            res = self.run_check(repo, '--base', 'main', '--pr-body', str(body), '--no-tests')
            self.assertEqual(res.returncode, 1)
            self.assertIn('FAIL size ', res.stdout)

            body.write_text(make_pr_body('设计 issue / Design issue: #42'), encoding='utf-8')
            res = self.run_check(repo, '--base', 'main', '--pr-body', str(body), '--no-tests')
            self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
            self.assertIn('CHECK size ', res.stdout)

            body.write_text(make_pr_body('设计 issue / Design issue: agreed in architecture review'), encoding='utf-8')
            res = self.run_check(repo, '--base', 'main', '--pr-body', str(body), '--no-tests')
            self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

            rev = self.run_check(repo, '--review', '--base', 'main', '--pr-body', str(body))
            self.assertEqual(rev.returncode, 0, rev.stdout + rev.stderr)
            self.assertIn('## Purpose and method', rev.stdout)
            self.assertIn('## Design rules', rev.stdout)
            self.assertIn('### Hard rules', rev.stdout)
            self.assertIn('## Examples', rev.stdout)
            self.assertIn('Fill in every table below', rev.stdout)

    def test_kernel_patch_series_bijection(self):
        with tempfile.TemporaryDirectory() as tmp:
            repo = init_sample_repo(tmp)
            pdir = repo / 'kernel/patches/xnu-test'
            for rel in ('droidvm/0001-import.patch', 'local/first-change.patch', 'platform/armdt-options.patch'):
                p = pdir / rel
                p.parent.mkdir(parents=True, exist_ok=True)
                p.write_text('SPDX-License-Identifier: APSL-2.0\n', encoding='utf-8')
            (pdir / 'series').write_text(
                '# SPDX-License-Identifier: APSL-2.0\ndroidvm/0001-import.patch\nlocal/first-change.patch\n',
                encoding='utf-8',
            )
            run_git(repo, 'add', '.')
            run_git(repo, 'commit', '-q', '-m', 'kernel: add matching patch series')
            run_git(repo, 'checkout', '-q', '-b', 'feat')

            # Normal matching series (with platform/ outside series) passes.
            (pdir / 'local/second-change.patch').write_text('SPDX-License-Identifier: APSL-2.0\n', encoding='utf-8')
            (pdir / 'series').write_text(
                '# SPDX-License-Identifier: APSL-2.0\ndroidvm/0001-import.patch\n'
                'local/first-change.patch\nlocal/second-change.patch\n',
                encoding='utf-8',
            )
            run_git(repo, 'add', '.')
            run_git(repo, 'commit', '-q', '-m', 'kernel: add second local patch')
            res = self.run_check(repo, '--base', 'main', '--no-tests')
            self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

            # Extra patch file not in series fails.
            (pdir / 'local/extra.patch').write_text('SPDX-License-Identifier: APSL-2.0\n', encoding='utf-8')
            run_git(repo, 'add', '.')
            run_git(repo, 'commit', '-q', '--amend', '--no-edit')
            res = self.run_check(repo, '--base', 'main', '--no-tests')
            self.assertEqual(res.returncode, 1)
            self.assertIn('FAIL series kernel/patches/xnu-test/local/extra.patch', res.stdout)
            (pdir / 'local/extra.patch').unlink()
            run_git(repo, 'add', '-A')

            # Missing patch file listed in series fails.
            (pdir / 'series').write_text(
                '# SPDX-License-Identifier: APSL-2.0\ndroidvm/0001-import.patch\n'
                'local/first-change.patch\nlocal/second-change.patch\nlocal/missing.patch\n',
                encoding='utf-8',
            )
            run_git(repo, 'add', '.')
            run_git(repo, 'commit', '-q', '--amend', '--no-edit')
            res = self.run_check(repo, '--base', 'main', '--no-tests')
            self.assertEqual(res.returncode, 1)
            self.assertIn('FAIL series kernel/patches/xnu-test/series: lists missing patch "local/missing.patch"',
                          res.stdout)

            # Duplicate line in series fails.
            (pdir / 'series').write_text(
                '# SPDX-License-Identifier: APSL-2.0\ndroidvm/0001-import.patch\n'
                'local/first-change.patch\nlocal/second-change.patch\nlocal/first-change.patch\n',
                encoding='utf-8',
            )
            run_git(repo, 'add', '.')
            run_git(repo, 'commit', '-q', '--amend', '--no-edit')
            res = self.run_check(repo, '--base', 'main', '--no-tests')
            self.assertEqual(res.returncode, 1)
            self.assertIn('FAIL series kernel/patches/xnu-test/series: duplicate entry "local/first-change.patch"',
                          res.stdout)

    def test_new_rfc_headings_and_issue_templates_compatible(self):
        rfc_zh = (
            '### 问题定义与端到端价值\n实测窗口合成掉帧至 30 fps。\n\n'
            '### 行为参照与根因边界\n对照真 Mac IOMobileFramebuffer swap_wait 非零标志语义。\n\n'
            '### 最小架构机制与接口契约\n在拥有者模块按请求号精确等待，不加开关。\n\n'
            '### 验证矩阵与放行判据\n宿主机 ASan 单测改前必败、改后通过。\n'
        )
        rfc_en = (
            '### Problem Statement & End-to-End Impact\nContinuous animation drops to 30 fps.\n\n'
            '### Reference Specification & Root-Cause Origin\nStock macOS swap_wait accepts non-zero option bits.\n\n'
            '### Minimal Architecture & Interface Contract\nHandle all option flags in the owning swap waiter.\n\n'
            '### Verification Matrix & Acceptance Criteria\nASan host unit test fails pre-fix and passes post-fix.\n'
        )
        with tempfile.TemporaryDirectory() as tmp:
            for idx, text in enumerate((rfc_zh, rfc_en)):
                plan = Path(tmp) / f'rfc_{idx}.md'
                plan.write_text(text, encoding='utf-8')
                res = self.run_check(REPO, '--plan', str(plan))
                self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

            # Unfilled PR template directly from .github/pull_request_template.md fails every section cleanly.
            repo = init_sample_repo(tmp)
            run_git(repo, 'checkout', '-q', '-b', 'feat')
            (repo / 'docs/note.md').write_text('<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->\n# Note\n',
                                               encoding='utf-8')
            run_git(repo, 'add', '.')
            run_git(repo, 'commit', '-q', '-m', 'docs: add sample note')
            res = self.run_check(repo, '--base', 'main',
                                 '--pr-body', str(REPO / '.github/pull_request_template.md'), '--no-tests')
            self.assertEqual(res.returncode, 1)
            self.assertIn('FAIL template 设计 issue / Design issue', res.stdout)
            self.assertIn('FAIL template ## 自审 / Self-review', res.stdout)

        for tmpl in ('bug_report.yml', 'design.yml', 'feature_request.yml'):
            path = REPO / '.github/ISSUE_TEMPLATE' / tmpl
            self.assertTrue(path.is_file(), f'missing {tmpl}')
            head = path.read_text(encoding='utf-8').splitlines()[:5]
            self.assertTrue(any('SPDX-License-Identifier:' in l for l in head), f'missing SPDX in {tmpl}')

    def test_inner_patch_effective_line_counter_and_host_test_gate(self):
        with tempfile.TemporaryDirectory() as tmp:
            repo = init_sample_repo(tmp)
            run_git(repo, 'checkout', '-q', '-b', 'feat')
            pdir = repo / 'drivers/soc/sample'
            pdir.mkdir(parents=True)

            # 1. Patch with >55 outer lines (headers, context, comments, blanks) but only 6 effective inner code lines:
            # must NOT trigger the >40 host-test gate.
            context = ''.join(f' int ctx_{i} = {i};\n' for i in range(45))
            comments = ''.join(f'+// explanatory comment {i}\n+\n' for i in range(8))
            inner_code = ''.join(f'+int changed_{i} = {i};\n' for i in range(6))
            patch_body = (
                '# SPDX-License-Identifier: BSD-2-Clause-Patent\n'
                'diff --git a/package/Sample/Sample.cpp b/package/Sample/Sample.cpp\n'
                'index 1111111..2222222 100644\n'
                '--- a/package/Sample/Sample.cpp\n'
                '+++ b/package/Sample/Sample.cpp\n'
                '@@ -1,45 +1,67 @@\n'
                + context + comments + inner_code
            )
            (pdir / 'small-change.patch').write_text(patch_body, encoding='utf-8')
            run_git(repo, 'add', '.')
            run_git(repo, 'commit', '-q', '-m', 'drivers/sample: patch six effective lines with large context')
            res = self.run_check(repo, '--base', 'main', '--no-tests')
            self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
            self.assertNotIn('FAIL tests', res.stdout)

            # 2. Patch with 45 effective inner non-test code lines and no host test update: must FAIL the tests gate.
            big_inner_code = ''.join(f'+int logic_{i} = {i};\n' for i in range(45))
            (pdir / 'small-change.patch').write_text(
                '# SPDX-License-Identifier: BSD-2-Clause-Patent\n'
                'diff --git a/package/Sample/Sample.cpp b/package/Sample/Sample.cpp\n'
                '--- a/package/Sample/Sample.cpp\n'
                '+++ b/package/Sample/Sample.cpp\n'
                '@@ -1,3 +1,48 @@\n'
                ' int base = 0;\n'
                + big_inner_code,
                encoding='utf-8',
            )
            run_git(repo, 'add', '.')
            run_git(repo, 'commit', '-q', '--amend',
                    '-m', 'drivers/sample: add forty-five effective patch code lines',
                    '-m', 'Verify the >40 effective changed code lines host-test gate.')
            res = self.run_check(repo, '--base', 'main', '--no-tests')
            self.assertEqual(res.returncode, 1)
            self.assertIn('FAIL tests ', res.stdout)
            self.assertIn('45 effective changed non-test code lines without host test updates', res.stdout)

            # 3. Adding an inner test hunk inside the same .patch satisfies test_changed without inflating non-test lines.
            (pdir / 'small-change.patch').write_text(
                (pdir / 'small-change.patch').read_text(encoding='utf-8')
                + 'diff --git a/package/Sample/tests/sample_host.cpp b/package/Sample/tests/sample_host.cpp\n'
                + '--- a/package/Sample/tests/sample_host.cpp\n'
                + '+++ b/package/Sample/tests/sample_host.cpp\n'
                + '@@ -1,2 +1,4 @@\n'
                + '+assert(logic_1 == 1);\n',
                encoding='utf-8',
            )
            run_git(repo, 'add', '.')
            run_git(repo, 'commit', '-q', '--amend', '--no-edit')
            res = self.run_check(repo, '--base', 'main', '--no-tests')
            self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

    def test_architectural_invariants_reject_violations_and_allow_clean_code(self):
        with tempfile.TemporaryDirectory() as tmp:
            repo = init_sample_repo(tmp)
            # Pre-seed an existing legacy file with pre-existing legacy constructs on main to verify zero false positives
            # when untouched or when lines around it are edited.
            legacy_dir = repo / 'drivers/soc/legacy'
            legacy_dir.mkdir(parents=True)
            (legacy_dir / 'PianoLegacy.cpp').write_text(
                '// SPDX-License-Identifier: BSD-2-Clause-Patent\n'
                'void existing_fn(void *ev) {\n'
                '    assert_wait(ev, 0);\n'
                '}\n',
                encoding='utf-8',
            )
            run_git(repo, 'add', '.')
            run_git(repo, 'commit', '-q', '-m', 'drivers/legacy: seed pre-existing baseline')

            # Case 1: editing an existing Piano* file with clean timed wait & comment mentioning proc_selfname passes.
            run_git(repo, 'checkout', '-q', '-b', 'clean-edit')
            (legacy_dir / 'PianoLegacy.cpp').write_text(
                '// SPDX-License-Identifier: BSD-2-Clause-Patent\n'
                '// Authenticate via entitlement, never proc_selfname( or NativeSandboxGrant.\n'
                '// Timeout from linux drivers/soc/qcom/sample.c.\n'
                'void existing_fn(void *ev) {\n'
                '    assert_wait(ev, 0);\n'
                '    assert_wait_deadline(ev, 0, 100);\n'
                '}\n',
                encoding='utf-8',
            )
            # Host mock under tests/ may define or call assert_wait( without failing.
            tdir = legacy_dir / 'tests'
            tdir.mkdir()
            (tdir / 'mock_host.cpp').write_text(
                '// SPDX-License-Identifier: GPL-2.0-only OR BSD-2-Clause-Patent\n'
                'int assert_wait(void *ev, int irq) { return ev != nullptr ? irq : -1; }\n',
                encoding='utf-8',
            )
            # Clean SoC and board new file names pass.
            (legacy_dir / 'Sm8750Helper.h').write_text(
                '// SPDX-License-Identifier: MIT OR GPL-2.0-only\n#pragma once\n',
                encoding='utf-8',
            )
            ub = repo / 'userland/torch'
            ub.mkdir(parents=True)
            (ub / 'erhai-torch.c').write_text(
                '// SPDX-License-Identifier: BSD-2-Clause-Patent\nint main(void) { return 0; }\n',
                encoding='utf-8',
            )
            run_git(repo, 'add', '.')
            run_git(repo, 'commit', '-q', '-m', 'drivers, userland: clean edits and dual-licensed additions')
            res = self.run_check(repo, '--base', 'main', '--no-tests')
            self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

            # Case 2: process-name security bypass (proc_selfname / NativeSandboxGrant) in kernel/ or drivers/ fails.
            run_git(repo, 'checkout', '-q', 'main')
            run_git(repo, 'checkout', '-q', '-b', 'bad-sec')
            (legacy_dir / 'ErhaiGate.cpp').write_text(
                '// SPDX-License-Identifier: BSD-2-Clause-Patent\n'
                'void check(char *buf) { proc_selfname(buf, 16); }\n'
                'const char *kKey = "NativeSandboxGrant";\n',
                encoding='utf-8',
            )
            run_git(repo, 'add', '.')
            run_git(repo, 'commit', '-q', '-m', 'drivers/legacy: add process-name check')
            res = self.run_check(repo, '--base', 'main', '--no-tests')
            self.assertEqual(res.returncode, 1)
            self.assertIn('FAIL arch ', res.stdout)
            self.assertIn('proc_selfname / NativeSandboxGrant', res.stdout)

            # Case 3a: GPL-only SPDX license in kernel/, boot/menu/, or userland/ ALWAYS fails (even if NOTICE names it).
            run_git(repo, 'checkout', '-q', 'main')
            run_git(repo, 'checkout', '-q', '-b', 'bad-kernel-gpl')
            (repo / 'NOTICE').write_text('SPDX-License-Identifier: BSD-2-Clause-Patent\n0001-gpl.patch\nmenu_gpl.py\n',
                                         encoding='utf-8')
            kp = repo / 'kernel/patches/xnu-gpl'
            kp.mkdir(parents=True)
            (kp / '0001-gpl.patch').write_text('# SPDX-License-Identifier: GPL-2.0-only\n', encoding='utf-8')
            (kp / 'series').write_text('# SPDX-License-Identifier: APSL-2.0\n0001-gpl.patch\n', encoding='utf-8')
            bm = repo / 'boot/menu'
            bm.mkdir(parents=True)
            (bm / 'menu_gpl.py').write_text('# SPDX-License-Identifier: GPL-2.0-only\n', encoding='utf-8')
            ul = repo / 'userland/sample'
            ul.mkdir(parents=True)
            (ul / 'erhai-gpl.c').write_text('// SPDX-License-Identifier: GPL-2.0-only\nint x;\n', encoding='utf-8')
            run_git(repo, 'add', '.')
            run_git(repo, 'commit', '-q', '-m', 'kernel, boot, userland: test gpl rejection')
            res = self.run_check(repo, '--base', 'main', '--no-tests')
            self.assertEqual(res.returncode, 1)
            self.assertIn('GPL-only SPDX licence "# SPDX-License-Identifier: GPL-2.0-only" in kernel/', res.stdout)
            self.assertIn('GPL-only SPDX licence "# SPDX-License-Identifier: GPL-2.0-only" in boot/', res.stdout)
            self.assertIn('GPL-only SPDX licence "// SPDX-License-Identifier: GPL-2.0-only" in userland/', res.stdout)

            # Case 3b: GPL-only SPDX license in drivers/ fails without NOTICE entry, passes once listed in NOTICE.
            run_git(repo, 'checkout', '-q', 'main')
            run_git(repo, 'checkout', '-q', '-b', 'driver-gpl-notice')
            (legacy_dir / 'Sm8750GplOnly.h').write_text(
                '// SPDX-License-Identifier: GPL-2.0-only\n#pragma once\n',
                encoding='utf-8',
            )
            run_git(repo, 'add', '.')
            run_git(repo, 'commit', '-q', '-m', 'drivers/legacy: add unlisted gpl-only header')
            res = self.run_check(repo, '--base', 'main', '--no-tests')
            self.assertEqual(res.returncode, 1)
            self.assertIn('FAIL arch ', res.stdout)
            self.assertIn('without a matching NOTICE entry', res.stdout)

            (repo / 'NOTICE').write_text(
                'SPDX-License-Identifier: BSD-2-Clause-Patent\n'
                'Imported Linux register definitions: drivers/soc/legacy/Sm8750GplOnly.h (GPL-2.0-only).\n',
                encoding='utf-8',
            )
            run_git(repo, 'add', 'NOTICE')
            run_git(repo, 'commit', '-q', '--amend', '--no-edit')
            res = self.run_check(repo, '--base', 'main', '--no-tests')
            self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

            # Case 4: untimed assert_wait( in drivers/ non-test C/C++/header fails.
            run_git(repo, 'checkout', '-q', 'main')
            run_git(repo, 'checkout', '-q', '-b', 'bad-wait')
            (legacy_dir / 'ErhaiWait.cpp').write_text(
                '// SPDX-License-Identifier: BSD-2-Clause-Patent\n'
                'void block_forever(void *ev) { assert_wait(ev, 0); }\n',
                encoding='utf-8',
            )
            run_git(repo, 'add', '.')
            run_git(repo, 'commit', '-q', '-m', 'drivers/legacy: add untimed wait')
            res = self.run_check(repo, '--base', 'main', '--no-tests')
            self.assertEqual(res.returncode, 1)
            self.assertIn('FAIL arch ', res.stdout)
            self.assertIn('untimed assert_wait()', res.stdout)

            # Case 5: newly added Piano* / piano-* file or directory under drivers/ or userland/ fails.
            run_git(repo, 'checkout', '-q', 'main')
            run_git(repo, 'checkout', '-q', '-b', 'bad-name')
            (repo / 'drivers/soc/PianoNew').mkdir(parents=True)
            (repo / 'drivers/soc/PianoNew/Core.cpp').write_text(
                '// SPDX-License-Identifier: BSD-2-Clause-Patent\nint x;\n',
                encoding='utf-8',
            )
            (repo / 'userland/util').mkdir(parents=True)
            (repo / 'userland/util/piano-tool.c').write_text(
                '// SPDX-License-Identifier: BSD-2-Clause-Patent\nint main(void) { return 0; }\n',
                encoding='utf-8',
            )
            run_git(repo, 'add', '.')
            run_git(repo, 'commit', '-q', '-m', 'drivers, userland: add forbidden piano names')
            res = self.run_check(repo, '--base', 'main', '--no-tests')
            self.assertEqual(res.returncode, 1)
            self.assertIn('PianoNew', res.stdout)
            self.assertIn('piano-tool.c', res.stdout)

            # Case 6: net-added legacy class/namespace/JSON descriptor inside non-patch in-tree modules fails,
            # while `using namespace pianopower;` (external contract import) stays allowed.
            run_git(repo, 'checkout', '-q', 'main')
            run_git(repo, 'checkout', '-q', '-b', 'using-ns-ok')
            (legacy_dir / 'Sm8750Bar.cpp').write_text(
                '// SPDX-License-Identifier: BSD-2-Clause-Patent\n'
                'void f() { using namespace pianopower; }\n',
                encoding='utf-8',
            )
            run_git(repo, 'add', '.')
            run_git(repo, 'commit', '-q', '-m', 'drivers/legacy: allow external using namespace import')
            res = self.run_check(repo, '--base', 'main', '--no-tests')
            self.assertEqual(res.returncode, 0, res.stdout + res.stderr)

            run_git(repo, 'checkout', '-q', 'main')
            run_git(repo, 'checkout', '-q', '-b', 'bad-in-tree-symbol')
            (legacy_dir / 'Sm8750Foo.cpp').write_text(
                '// SPDX-License-Identifier: BSD-2-Clause-Patent\n'
                'namespace pianofoo { class PianoFoo {}; }\n',
                encoding='utf-8',
            )
            run_git(repo, 'add', '.')
            run_git(repo, 'commit', '-q', '-m', 'drivers/legacy: add legacy class inside promoted module')
            res = self.run_check(repo, '--base', 'main', '--no-tests')
            self.assertEqual(res.returncode, 1)
            self.assertIn('FAIL arch ', res.stdout)
            self.assertIn('Sm8750Foo.cpp', res.stdout)

    def test_upstream_tree_import_is_exempt_from_line_and_size_gates(self):
        with tempfile.TemporaryDirectory() as tmp:
            repo = init_sample_repo(tmp)
            run_git(repo, 'checkout', '-q', '-b', 'import')
            tree = repo / 'drivers/soc/upstream'
            (tree / 'PianoUp').mkdir(parents=True)
            (tree / 'ORIGIN.toml').write_text('# SPDX-License-Identifier: BSD-2-Clause-Patent\n', encoding='utf-8')
            (tree / 'PianoUp/PianoUp.cpp').write_text(
                '// SPDX-License-Identifier: BSD-2-Clause-Patent\n'
                '#pragma clang diagnostic ' 'ignored "-Wunused-variable"\n'
                'void name(char *buf) { proc_selfname(buf, 16); }\nclass PianoUp {};\n' + ''.join(f'int v{i} = {i};\n' for i in range(400)),
                encoding='utf-8')
            (repo / 'NOTICE').write_text('SPDX-License-Identifier: BSD-2-Clause-Patent\ndrivers/soc/upstream\n',
                                         encoding='utf-8')
            run_git(repo, 'add', '.')
            origin = 'Origin: upstream 0123456789abcdef0123456789abcdef01234567'
            message = ['-m', 'upstream: import the driver from upstream', '-m', 'Take the upstream files unchanged.']
            run_git(repo, 'commit', '-q', *message, '-m', origin)
            res = self.run_check(repo, '--base', 'main', '--no-tests')
            self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
            self.assertNotIn('CHECK size', res.stdout)

            # Without Origin:, the same lines are local code and checked in full.
            run_git(repo, 'commit', '-q', '--amend', *message)
            res = self.run_check(repo, '--base', 'main', '--no-tests')
            self.assertEqual(res.returncode, 1)
            self.assertIn('FAIL dead ', res.stdout)
            self.assertIn('FAIL arch ', res.stdout)
            self.assertIn('CHECK size', res.stdout)

            # Neither is an Origin: commit that also changes code outside the tree.
            (repo / 'drivers/soc/local.cpp').write_text('// SPDX-License-Identifier: BSD-2-Clause-Patent\nint x;\n',
                                                        encoding='utf-8')
            run_git(repo, 'add', '.')
            run_git(repo, 'commit', '-q', '--amend', *message, '-m', origin)
            res = self.run_check(repo, '--base', 'main', '--no-tests')
            self.assertEqual(res.returncode, 1)
            self.assertIn('FAIL arch ', res.stdout)


    def test_removing_one_of_two_identical_test_copies_keeps_the_test(self):
        with tempfile.TemporaryDirectory() as tmp:
            repo = init_sample_repo(tmp)
            body = '// SPDX-License-Identifier: BSD-2-Clause-Patent\nint main(void) { return 0; }\n'
            for tree in ('a', 'b'):
                (repo / f'drivers/soc/{tree}/tests').mkdir(parents=True)
                (repo / f'drivers/soc/{tree}/tests/check.c').write_text(body, encoding='utf-8')
            (repo / 'drivers/soc/b/tests/only.c').write_text(body + '// b\n', encoding='utf-8')
            run_entry(repo, 'cc drivers/soc/a/tests/check.c', 'cc drivers/soc/b/tests/check.c', 'cc drivers/soc/b/tests/only.c')
            run_git(repo, 'add', '.')
            run_git(repo, 'commit', '-q', '-m', 'base: two copies of a test')
            run_git(repo, 'checkout', '-q', '-b', 'dedupe')
            run_git(repo, 'rm', '-q', 'drivers/soc/b/tests/check.c')
            message = ['-m', 'b: use the test of a', '-m', 'The copy in b is identical to the one in a.']
            run_git(repo, 'commit', '-q', *message)
            res = self.run_check(repo, '--base', 'main', '--no-tests')
            self.assertNotIn('FAIL dead ', res.stdout)

            # A test that runs and whose content is nowhere else is still a deleted test.
            run_git(repo, 'rm', '-q', 'drivers/soc/b/tests/only.c')
            run_git(repo, 'commit', '-q', '--amend', *message)
            res = self.run_check(repo, '--base', 'main', '--no-tests')
            self.assertIn('FAIL dead ', res.stdout)
            self.assertIn('only.c', res.stdout)

    def test_negated_host_test_line_must_fail_the_test(self):
        with tempfile.TemporaryDirectory() as tmp:
            repo = init_sample_repo(tmp)
            run_git(repo, 'checkout', '-q', '-b', 'feat')
            (repo / 'tests').mkdir()
            table = repo / 'tests/host-tests.toml'
            run = "! grep -q bad README\\ntrue\\ncat <<'EOF'\\n! not shell\\nEOF\\n"
            table.write_text('# SPDX-License-Identifier: BSD-2-Clause-Patent\n'
                             f'[[test]]\nname = "absent"\npaths = ["README"]\nrun = "{run}"\n', encoding='utf-8')
            run_git(repo, 'add', '.')
            run_git(repo, 'commit', '-q', '-m', 'tests: forbid a string', '-m', 'Assert that README never says bad.')
            res = self.run_check(repo, '--base', 'main', '--no-tests')
            self.assertIn('FAIL tests absent: "! grep -q bad README" never fails the test', res.stdout)
            self.assertNotIn('! not shell', res.stdout)

            table.write_text(table.read_text(encoding='utf-8').replace('README\\n', 'README || exit 1\\n', 1),
                             encoding='utf-8')
            run_git(repo, 'commit', '-q', '-a', '--amend', '--no-edit')
            res = self.run_check(repo, '--base', 'main', '--no-tests')
            self.assertNotIn('FAIL tests absent', res.stdout)

    def test_removing_a_test_with_the_code_it_includes_is_not_a_deleted_test(self):
        with tempfile.TemporaryDirectory() as tmp:
            repo = init_sample_repo(tmp)
            spdx = '// SPDX-License-Identifier: BSD-2-Clause-Patent\n'
            (repo / 'drivers/soc/a/tests').mkdir(parents=True)
            (repo / 'drivers/soc/a/Gone.h').write_text(spdx + 'static inline int gone(void) { return 0; }\n', encoding='utf-8')
            (repo / 'drivers/soc/a/Kept.h').write_text(spdx + 'static inline int kept(void) { return 0; }\n', encoding='utf-8')
            (repo / 'drivers/soc/a/tests/helper.h').write_text(spdx + '#define HELPER 0\n', encoding='utf-8')
            (repo / 'drivers/soc/a/tests/gone.c').write_text(
                spdx + '#include "Gone.h"\n#include "helper.h"\nint main(void) { return gone() + HELPER; }\n', encoding='utf-8')
            (repo / 'drivers/soc/a/tests/kept.c').write_text(spdx + '#include "Kept.h"\nint main(void) { return kept(); }\n',
                                                             encoding='utf-8')
            run_entry(repo, 'cc drivers/soc/a/tests/gone.c', 'cc drivers/soc/a/tests/kept.c')
            run_git(repo, 'add', '.')
            run_git(repo, 'commit', '-q', '-m', 'base: two headers and their tests')
            run_git(repo, 'checkout', '-q', '-b', 'remove')
            run_git(repo, 'rm', '-q', 'drivers/soc/a/Gone.h', 'drivers/soc/a/tests/gone.c', 'drivers/soc/a/tests/helper.h')
            message = ['-m', 'a: remove gone', '-m', 'Nothing builds Gone.h.']
            run_git(repo, 'commit', '-q', *message)
            res = self.run_check(repo, '--base', 'main', '--no-tests')
            self.assertNotIn('FAIL dead ', res.stdout)

            # The test of code that stays is still a deleted test.
            run_git(repo, 'rm', '-q', 'drivers/soc/a/tests/kept.c')
            run_git(repo, 'commit', '-q', '--amend', *message)
            res = self.run_check(repo, '--base', 'main', '--no-tests')
            self.assertIn('FAIL dead ', res.stdout)
            self.assertIn('kept.c', res.stdout)
            self.assertNotIn('gone.c', res.stdout)

    def test_removing_the_checks_of_removed_code_keeps_the_test(self):
        with tempfile.TemporaryDirectory() as tmp:
            repo = init_sample_repo(tmp)
            spdx = '// SPDX-License-Identifier: BSD-2-Clause-Patent\n'
            head = spdx + '#include "Plans.h"\n#define CHECK(x) if (!(x)) return 1\nint main(void) {\n'
            kept = '    CHECK(kept_plan());\n'
            gone = '    int g = gone_plan();\n    CHECK(g == 1);\n'
            tail = '    return 0;\n}\n'
            (repo / 'drivers/soc/a/tests').mkdir(parents=True)
            (repo / 'drivers/soc/a/Plans.h').write_text(
                spdx + 'static inline int gone_plan(void) { return 1; }\nstatic inline int kept_plan(void) { return 1; }\n',
                encoding='utf-8')
            (repo / 'drivers/soc/a/tests/plans.c').write_text(head + kept + '    int k = 0;\n' + gone + tail, encoding='utf-8')
            run_git(repo, 'add', '.')
            run_git(repo, 'commit', '-q', '-m', 'base: two plans and their checks')
            run_git(repo, 'checkout', '-q', '-b', 'remove')
            (repo / 'drivers/soc/a/Plans.h').write_text(spdx + 'static inline int kept_plan(void) { return 1; }\n',
                                                        encoding='utf-8')
            (repo / 'drivers/soc/a/tests/plans.c').write_text(head + kept + '    int k = 0;\n' + tail, encoding='utf-8')
            message = ['-m', 'a: remove gone_plan', '-m', 'Nothing calls it.']
            run_git(repo, 'commit', '-q', '-a', *message)
            res = self.run_check(repo, '--base', 'main', '--no-tests')
            self.assertNotIn('FAIL dead ', res.stdout)

            # The check of code that stays is still a removed assertion.
            (repo / 'drivers/soc/a/tests/plans.c').write_text(head + '    int k = 0;\n' + tail, encoding='utf-8')
            run_git(repo, 'commit', '-q', '-a', '--amend', *message)
            res = self.run_check(repo, '--base', 'main', '--no-tests')
            self.assertIn('FAIL dead ', res.stdout)
            self.assertIn('removes 1 assertion', res.stdout)
    def test_removing_a_test_through_its_helpers_or_runner_with_the_code_is_not_a_deleted_test(self):
        with tempfile.TemporaryDirectory() as tmp:
            repo = init_sample_repo(tmp)
            spdx = '// SPDX-License-Identifier: BSD-2-Clause-Patent\n'
            (repo / 'drivers/soc/a/tests').mkdir(parents=True)
            (repo / 'drivers/soc/a/Gone.h').write_text(spdx + 'int gone(void);\n', encoding='utf-8')
            (repo / 'drivers/soc/a/Gone.c').write_text(spdx + '#include "Gone.h"\nint gone(void) { return 0; }\n',
                                                     encoding='utf-8')
            (repo / 'drivers/soc/a/Kept.c').write_text(spdx + 'int kept(void) { return 0; }\n', encoding='utf-8')
            (repo / 'drivers/soc/a/tests/real.h').write_text(spdx + '#include "Gone.h"\n', encoding='utf-8')
            (repo / 'drivers/soc/a/tests/sim.c').write_text(spdx + '#include "real.h"\nint main(void) { return gone(); }\n',
                                                          encoding='utf-8')
            (repo / 'drivers/soc/a/tests/run.sh').write_text(
                '#!/bin/sh\n# SPDX-License-Identifier: BSD-2-Clause-Patent\ncc "$D/Gone.c" tests/sim.c\n', encoding='utf-8')
            (repo / 'drivers/soc/a/tests/run-kept.sh').write_text(
                '#!/bin/sh\n# SPDX-License-Identifier: BSD-2-Clause-Patent\ncc "$D/Kept.c"\n', encoding='utf-8')
            run_entry(repo, 'sh drivers/soc/a/tests/run.sh', 'sh drivers/soc/a/tests/run-kept.sh')
            run_git(repo, 'add', '.')
            run_git(repo, 'commit', '-q', '-m', 'base: a library, its tests and runners')
            run_git(repo, 'checkout', '-q', '-b', 'remove')
            run_git(repo, 'rm', '-q', 'drivers/soc/a/Gone.h', 'drivers/soc/a/Gone.c', 'drivers/soc/a/tests/real.h',
                    'drivers/soc/a/tests/sim.c', 'drivers/soc/a/tests/run.sh')
            message = ['-m', 'a: remove gone', '-m', 'Nothing builds Gone.c.']
            run_git(repo, 'commit', '-q', *message)
            res = self.run_check(repo, '--base', 'main', '--no-tests')
            self.assertNotIn('FAIL dead ', res.stdout)

            # A runner of code that stays is still a deleted test.
            run_git(repo, 'rm', '-q', 'drivers/soc/a/tests/run-kept.sh')
            run_git(repo, 'commit', '-q', '--amend', *message)
            res = self.run_check(repo, '--base', 'main', '--no-tests')
            self.assertIn('FAIL dead ', res.stdout)
            self.assertIn('run-kept.sh', res.stdout)
            self.assertNotIn('sim.c', res.stdout)

    def test_removing_a_test_nothing_runs_is_not_a_deleted_test(self):
        with tempfile.TemporaryDirectory() as tmp:
            repo = init_sample_repo(tmp)
            spdx = '// SPDX-License-Identifier: BSD-2-Clause-Patent\n'
            test = spdx + '#include "Kept.h"\nint main(void) { return kept(); }\n'
            (repo / 'drivers/soc/a/tests').mkdir(parents=True)
            (repo / 'drivers/soc/a/Kept.h').write_text(spdx + 'static inline int kept(void) { return 0; }\n', encoding='utf-8')
            for name in ('named.c', 'orphan.c', 'swept_one.c'):
                (repo / f'drivers/soc/a/tests/{name}').write_text(test + f'// {name}\n', encoding='utf-8')
            (repo / 'drivers/soc/a/tests/sweep.py').write_text(
                '# SPDX-License-Identifier: BSD-2-Clause-Patent\nfrom pathlib import Path\n'
                "for test in sorted(Path(__file__).parent.glob('swept_*.c')):\n    print(test)\n", encoding='utf-8')
            run_entry(repo, 'cc drivers/soc/a/tests/named.c', 'python3 drivers/soc/a/tests/sweep.py')
            run_git(repo, 'add', '.')
            run_git(repo, 'commit', '-q', '-m', 'base: a header, its tests and their runners')
            run_git(repo, 'checkout', '-q', '-b', 'remove')
            run_git(repo, 'rm', '-q', 'drivers/soc/a/tests/orphan.c')
            message = ['-m', 'a: remove the test nothing runs', '-m', 'No runner names it, so it cannot fail.']
            run_git(repo, 'commit', '-q', *message)
            res = self.run_check(repo, '--base', 'main', '--no-tests')
            self.assertNotIn('FAIL dead ', res.stdout)

            # A test a runner beside it takes by a glob, and one the host tests name, still run code that stays.
            run_git(repo, 'rm', '-q', 'drivers/soc/a/tests/swept_one.c', 'drivers/soc/a/tests/named.c')
            run_git(repo, 'commit', '-q', '--amend', *message)
            res = self.run_check(repo, '--base', 'main', '--no-tests')
            self.assertIn('FAIL dead ', res.stdout)
            self.assertIn('swept_one.c', res.stdout)
            self.assertIn('named.c', res.stdout)
            self.assertNotIn('orphan.c', res.stdout)


if __name__ == '__main__':
    unittest.main()
