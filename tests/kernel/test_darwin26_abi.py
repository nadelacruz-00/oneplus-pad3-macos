#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Host checks for Darwin 26 / macOS 27.3 syscall ABI patches."""
from pathlib import Path
import unittest


PATCH = (Path(__file__).resolve().parents[2] / 'kernel/patches/xnu-12377.121.6/local'
         / 'bsd-system-calls-and-descriptor-flags-of-Darwin-26.patch')


class Darwin26AbiTests(unittest.TestCase):
    def setUp(self):
        self.patch = PATCH.read_text()

    def test_pipe2_returns_via_retval(self):
        self.assertIn('+pipe2(proc_t p, struct pipe2_args *uap, int32_t *retval)', self.patch)
        self.assertIn('+\treturn pipe_common(p, uap->flags, retval);', self.patch)
        self.assertNotIn('copyout(fds, uap->fildes, sizeof(fds))', self.patch)

    def test_clofork_and_the_at_calls(self):
        self.assertIn('((fp->fp_flags & FP_CLOFORK) ? FD_CLOFORK : 0);', self.patch)
        self.assertIn('+#define F_DUPFD_CLOFORK         115', self.patch)
        self.assertIn('+\tcase F_DUPFD_CLOFORK:', self.patch)
        self.assertIn('+\t\t    (cmd == F_DUPFD_CLOFORK ? FP_CLOFORK : 0), retval);', self.patch)
        self.assertIn('+#include "k27_fd_clofork.h"', self.patch)
        self.assertIn('+\t\tfp->fp_flags = (fileproc_flags_t)k27_fd_apply_setfd_clofork(', self.patch)
        self.assertIn('+	if (guard_attrs != 0) {', self.patch)
        self.assertIn('+	case DTYPE_KQUEUE:', self.patch)
        self.assertIn('+	case DTYPE_NETPOLICY:', self.patch)
        self.assertIn('+	case DTYPE_CHANNEL:', self.patch)
        self.assertIn('+	case DTYPE_NEXUS:', self.patch)
        self.assertNotIn('!(fp->fp_guard_attrs & GUARD_CLOSE)', self.patch)
        self.assertIn('+	if (uap->flag & ~(AT_SYMLINK_NOFOLLOW | AT_SYMLINK_NOFOLLOW_ANY | AT_RESOLVE_BENEATH)) {', self.patch)
        self.assertIn('+	if (options & FSOPT_RESOLVE_BENEATH) {', self.patch)
        self.assertIn('+		nd.ni_flag |= NAMEI_RESOLVE_BENEATH;', self.patch)


if __name__ == '__main__':
    unittest.main()
