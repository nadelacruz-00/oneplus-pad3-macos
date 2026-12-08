#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Host checks for Darwin 26 / macOS 27.3 syscall ABI patches."""
from pathlib import Path
import unittest


PATCH_ROOT = Path(__file__).resolve().parents[2] / 'kernel/patches/xnu-12377.121.6'


class Darwin26AbiTests(unittest.TestCase):
    def test_series_order(self):
        lines = [
            line.strip()
            for line in (PATCH_ROOT / 'series').read_text().splitlines()
            if line.strip() and not line.strip().startswith('#')
        ]
        i0 = lines.index('sm8750/k273/0001-darwin26-syscalls.patch')
        self.assertEqual(lines[i0 + 1], 'sm8750/k273/0002-k273-pipe2-retval-abi.patch')
        self.assertEqual(lines[i0 + 2], 'sm8750/k273/0003-k273-pipe2-clofork.patch')
        i_local = lines.index('local/bsd-complete-darwin26-clofork-and-at-syscall-semantics.patch')
        self.assertGreater(i_local, i0 + 2)
        self.assertNotIn('local/vfs-mark-paired-boot-volume-group-and-enable-volfs.patch', lines)

    def test_pipe2_returns_via_retval(self):
        patch = (PATCH_ROOT / 'sm8750/k273/0002-k273-pipe2-retval-abi.patch').read_text()
        self.assertIn('+pipe2(proc_t p, struct pipe2_args *uap, int32_t *retval)', patch)
        self.assertIn('+\treturn pipe_common(p, uap->flags, retval);', patch)
        self.assertIn('-\terror = copyout(fds, uap->fildes, sizeof(fds));', patch)

    def test_fcntl_getfd_reports_clofork(self):
        patch = (PATCH_ROOT / 'sm8750/k273/0003-k273-pipe2-clofork.patch').read_text()
        self.assertIn('((fp->fp_flags & FP_CLOFORK) ? FD_CLOFORK : 0);', patch)

    def test_local_abi_completion_patch(self):
        patch = (PATCH_ROOT / 'local/bsd-complete-darwin26-clofork-and-at-syscall-semantics.patch').read_text()
        self.assertIn('+#define F_DUPFD_CLOFORK         115', patch)
        self.assertIn('+\tcase F_DUPFD_CLOFORK:', patch)
        self.assertIn('+\t\t    (cmd == F_DUPFD_CLOFORK ? FP_CLOFORK : 0), retval);', patch)
        self.assertIn('+#include "k27_fd_clofork.h"', patch)
        self.assertIn('+\t\tfp->fp_flags = (fileproc_flags_t)k27_fd_apply_setfd_clofork(', patch)
        self.assertIn('+	if (guard_attrs != 0) {', patch)
        self.assertIn('+	case DTYPE_KQUEUE:', patch)
        self.assertIn('+	case DTYPE_NETPOLICY:', patch)
        self.assertIn('+	case DTYPE_CHANNEL:', patch)
        self.assertIn('+	case DTYPE_NEXUS:', patch)
        self.assertNotIn('!(fp->fp_guard_attrs & GUARD_CLOSE)', patch)
        self.assertIn('+	if (uap->flag & ~(AT_SYMLINK_NOFOLLOW | AT_SYMLINK_NOFOLLOW_ANY | AT_RESOLVE_BENEATH)) {', patch)
        self.assertIn('-	if (uap->flag & AT_UNIQUE) {', patch)
        self.assertIn('+	if (options & FSOPT_RESOLVE_BENEATH) {', patch)
        self.assertIn('+		nd.ni_flag |= NAMEI_RESOLVE_BENEATH;', patch)


if __name__ == '__main__':
    unittest.main()
