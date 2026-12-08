// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host test for F_SETFD FP_CLOFORK retention on guarded and kernel-enforced descriptors.

#include <assert.h>

#define FD_CLOEXEC      1
#define FD_CLOFORK      2

#define FP_CLOEXEC      0x01
#define FP_CLOFORK      0x02
#define FP_SELCONFLICT  0x10

#define GUARD_CLOSE     (1u << 0)
#define GUARD_DUP       (1u << 1)

enum {
	DTYPE_VNODE = 1,
	DTYPE_SOCKET,
	DTYPE_PSXSHM,
	DTYPE_PSXSEM,
	DTYPE_KQUEUE,
	DTYPE_PIPE,
	DTYPE_FSEVENTS,
	DTYPE_ATALK,
	DTYPE_NETPOLICY,
	DTYPE_CHANNEL,
	DTYPE_NEXUS,
};

#include "k27_fd_clofork.h"

int
main(void)
{
	/* Regular unguarded descriptors can freely set and clear FP_CLOFORK. */
	const int normal_types[] = {DTYPE_VNODE, DTYPE_PIPE, DTYPE_SOCKET};
	for (unsigned i = 0; i < sizeof(normal_types) / sizeof(normal_types[0]); i++) {
		unsigned int flags = FP_SELCONFLICT;
		flags = k27_fd_apply_setfd_clofork(flags, FD_CLOEXEC | FD_CLOFORK, 0, normal_types[i]);
		assert((flags & (FP_CLOFORK | FP_SELCONFLICT)) == (FP_CLOFORK | FP_SELCONFLICT));
		assert((flags & FP_CLOEXEC) == 0);

		flags = k27_fd_apply_setfd_clofork(flags, FD_CLOEXEC, 0, normal_types[i]);
		assert(flags == FP_SELCONFLICT);
	}

	/* Guarded descriptor without GUARD_CLOSE (GUARD_DUP only) must retain FP_CLOFORK. */
	{
		unsigned int flags = FP_CLOEXEC | FP_CLOFORK | FP_SELCONFLICT;
		flags = k27_fd_apply_setfd_clofork(flags, FD_CLOEXEC, GUARD_DUP, DTYPE_VNODE);
		assert((flags & FP_CLOFORK) != 0);
		assert((flags & FP_SELCONFLICT) != 0);

		flags = k27_fd_apply_setfd_clofork(flags, 0, GUARD_DUP, DTYPE_PIPE);
		assert((flags & FP_CLOFORK) != 0);
	}

	/* Guarded descriptor with GUARD_CLOSE likewise retains FP_CLOFORK. */
	{
		unsigned int flags = FP_CLOEXEC | FP_CLOFORK;
		flags = k27_fd_apply_setfd_clofork(flags, FD_CLOEXEC, GUARD_CLOSE | GUARD_DUP, DTYPE_VNODE);
		assert((flags & FP_CLOFORK) != 0);
	}

	/* Kernel-forced non-inheritable fd types retain FP_CLOFORK even without a guard. */
	const int forced_types[] = {DTYPE_KQUEUE, DTYPE_NETPOLICY, DTYPE_CHANNEL, DTYPE_NEXUS};
	for (unsigned i = 0; i < sizeof(forced_types) / sizeof(forced_types[0]); i++) {
		unsigned int flags = FP_CLOEXEC | FP_CLOFORK;
		flags = k27_fd_apply_setfd_clofork(flags, FD_CLOEXEC, 0, forced_types[i]);
		assert((flags & FP_CLOFORK) != 0);

		flags = k27_fd_apply_setfd_clofork(flags, 0, 0, forced_types[i]);
		assert((flags & FP_CLOFORK) != 0);
	}

	return 0;
}
