// SPDX-License-Identifier: BSD-2-Clause-Patent
// Development probe verifying macOS 27.3 kernel ABI semantics.

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* Darwin 26 / macOS 27.3 constants absent from the 26.1 SDK headers (bsd/sys/fcntl.h, fcntl_private.h, guarded.h). */
#ifndef O_CLOFORK
#define O_CLOFORK 0x08000000
#endif
#ifndef FD_CLOFORK
#define FD_CLOFORK 2
#endif
#ifndef F_DUPFD_CLOFORK
#define F_DUPFD_CLOFORK 115
#endif
#ifndef AT_UNIQUE
#define AT_UNIQUE 0x8000
#endif
#ifndef FSOPT_RESOLVE_BENEATH
#define FSOPT_RESOLVE_BENEATH 0x00001000
#endif
#ifndef GUARD_CLOSE
#define GUARD_CLOSE (1u << 0)
#endif
#ifndef GUARD_DUP
#define GUARD_DUP (1u << 1)
#endif

typedef uint64_t erhai_guardid_t;
extern int guarded_open_np(const char *path, const erhai_guardid_t *guard,
    unsigned int guardflags, int flags, ...);
extern int guarded_close_np(int fd, const erhai_guardid_t *guard);

typedef int (*pipe2_fn)(int fildes[2], int flags);
typedef int (*dup3_fn)(int oldd, int newd, int flags);
typedef int (*fchflagsat_fn)(int fd, const char *path, uint32_t flags, int flag);
typedef mode_t (*getumask_fn)(void);
typedef int (*fsctlat_fn)(int fd, const char *path, unsigned long cmd, void *data, unsigned int options);
typedef int (*guarded_ftruncate_np_fn)(int fd, const erhai_guardid_t *guard, off_t length);

static int
check_pipe2(void)
{
	pipe2_fn fn = (pipe2_fn)dlsym(RTLD_DEFAULT, "pipe2");
	if (!fn) {
		return -1;
	}
	int fds[2] = {-1, -1};
	if (fn(fds, O_CLOEXEC | O_CLOFORK | O_NONBLOCK) != 0) {
		return -1;
	}
	if (fds[0] <= 2 || fds[1] <= 2 || fds[0] == fds[1]) {
		if (fds[0] > 2) close(fds[0]);
		if (fds[1] > 2) close(fds[1]);
		return -1;
	}
	int fdflags0 = fcntl(fds[0], F_GETFD);
	int fdflags1 = fcntl(fds[1], F_GETFD);
	int flflags = fcntl(fds[0], F_GETFL);
	char msg[2] = {'o', 'k'}, buf[2] = {0, 0};
	ssize_t wn = write(fds[1], msg, 2);
	ssize_t rn = read(fds[0], buf, 2);
	close(fds[0]);
	close(fds[1]);
	if (fdflags0 != (FD_CLOEXEC | FD_CLOFORK) || fdflags1 != (FD_CLOEXEC | FD_CLOFORK)) {
		return -1;
	}
	if ((flflags & O_NONBLOCK) == 0 || wn != 2 || rn != 2 || memcmp(buf, "ok", 2) != 0) {
		return -1;
	}
	int bad[2] = {-1, -1};
	errno = 0;
	if (fn(bad, 0x40000000) != -1 || errno != EINVAL) {
		if (bad[0] >= 0) close(bad[0]);
		if (bad[1] >= 0) close(bad[1]);
		return -1;
	}
	return 0;
}

static int
check_dup3(int fd)
{
	dup3_fn fn = (dup3_fn)dlsym(RTLD_DEFAULT, "dup3");
	if (!fn) {
		return -1;
	}
	errno = 0;
	if (fn(fd, fd, 0) != -1 || errno != EINVAL) {
		return -1;
	}
	int probe = dup(fd);
	if (probe < 0) {
		return -1;
	}
	int dst = fn(fd, probe, O_CLOEXEC | O_CLOFORK);
	if (dst != probe) {
		close(probe);
		return -1;
	}
	int got = fcntl(dst, F_GETFD);
	close(dst);
	if (got != (FD_CLOEXEC | FD_CLOFORK)) {
		return -1;
	}
	errno = 0;
	if (fn(fd, probe, 0x40000000) != -1 || errno != EINVAL) {
		return -1;
	}
	return 0;
}

static int
check_fcntl_setfd(int fd)
{
	if (fcntl(fd, F_SETFD, FD_CLOEXEC | FD_CLOFORK) != 0) {
		return -1;
	}
	if (fcntl(fd, F_GETFD) != (FD_CLOEXEC | FD_CLOFORK)) {
		return -1;
	}
	if (fcntl(fd, F_SETFD, FD_CLOEXEC) != 0) {
		return -1;
	}
	if (fcntl(fd, F_GETFD) != FD_CLOEXEC) {
		return -1;
	}
	if (fcntl(fd, F_SETFD, 0) != 0 || fcntl(fd, F_GETFD) != 0) {
		return -1;
	}
	return 0;
}

static int
check_fdupfd_clofork(int fd)
{
	int d = fcntl(fd, F_DUPFD_CLOFORK, 0);
	if (d < 0) {
		return -1;
	}
	int got = fcntl(d, F_GETFD);
	close(d);
	return got == FD_CLOFORK ? 0 : -1;
}

/* Guarded fds without GUARD_CLOSE must still retain FP_CLOFORK across F_SETFD(FD_CLOEXEC); check via F_GETFD without forking. */
static int
check_guarded_clofork(const char *path)
{
	const erhai_guardid_t guard = 0x4552484149434C46ULL;
	int fd = guarded_open_np(path, &guard, GUARD_DUP, O_CREAT | O_RDWR | O_TRUNC | O_CLOEXEC, 0600);
	if (fd < 0) {
		return -1;
	}
	int before = fcntl(fd, F_GETFD);
	int set_rc = fcntl(fd, F_SETFD, FD_CLOEXEC);
	int after = fcntl(fd, F_GETFD);
	int close_rc = close(fd);
	if (before != (FD_CLOEXEC | FD_CLOFORK) || set_rc != 0 ||
	    after != (FD_CLOEXEC | FD_CLOFORK) || close_rc != 0) {
		return -1;
	}
	return 0;
}

static int
check_getumask(void)
{
	getumask_fn fn = (getumask_fn)dlsym(RTLD_DEFAULT, "getumask");
	if (!fn) {
		return -1;
	}
	mode_t first = fn();
	mode_t prev = umask(0077);
	mode_t second = fn();
	umask(prev);
	return (first == prev && second == 0077 && fn() == prev) ? 0 : -1;
}

static int
check_fchflagsat(int dirfd)
{
	fchflagsat_fn fn = (fchflagsat_fn)dlsym(RTLD_DEFAULT, "fchflagsat");
	if (!fn) {
		return -1;
	}
	int f = openat(dirfd, "flag_test", O_CREAT | O_RDWR | O_TRUNC, 0600);
	if (f < 0) {
		return -1;
	}
	close(f);
	if (fn(dirfd, "flag_test", UF_NODUMP, 0) != 0) {
		return -1;
	}
	struct stat st;
	if (fstatat(dirfd, "flag_test", &st, 0) != 0 || (st.st_flags & UF_NODUMP) == 0) {
		return -1;
	}
	if (fn(dirfd, "flag_test", 0, 0) != 0) {
		return -1;
	}
	if (fstatat(dirfd, "flag_test", &st, 0) != 0 || (st.st_flags & UF_NODUMP) != 0) {
		return -1;
	}
	errno = 0;
	if (fn(dirfd, "flag_test", 0, AT_UNIQUE) != -1 || errno != EINVAL) {
		return -1;
	}
	return 0;
}

static int
check_fsctlat(int subfd)
{
	fsctlat_fn fn = (fsctlat_fn)dlsym(RTLD_DEFAULT, "fsctlat");
	if (!fn) {
		return -1;
	}
	errno = 0;
	if (fn(subfd, "..", 0, NULL, FSOPT_RESOLVE_BENEATH) != -1 || errno != ENOTCAPABLE) {
		return -1;
	}
	return 0;
}

static int
check_guarded_ftruncate(const char *path)
{
	guarded_ftruncate_np_fn fn = (guarded_ftruncate_np_fn)dlsym(RTLD_DEFAULT, "guarded_ftruncate_np");
	if (!fn) {
		return -1;
	}
	const erhai_guardid_t guard = 0x4552484149545255ULL;
	int fd = guarded_open_np(path, &guard, GUARD_CLOSE | GUARD_DUP, O_CREAT | O_RDWR | O_TRUNC | O_CLOEXEC, 0600);
	if (fd < 0) {
		return -1;
	}
	char payload[16];
	memset(payload, 'A', sizeof(payload));
	ssize_t wn = write(fd, payload, sizeof(payload));
	int tr = fn(fd, &guard, 4);
	struct stat st;
	int sr = fstat(fd, &st);
	int cr = guarded_close_np(fd, &guard);
	return (wn == 16 && tr == 0 && sr == 0 && st.st_size == 4 && cr == 0) ? 0 : -1;
}

int
main(void)
{
	char tmpdir[] = "/tmp/erhai-abi-XXXXXX";
	if (!mkdtemp(tmpdir)) {
		printf("FAIL abi-probe: mkdtemp errno=%d (0/9)\n", errno);
		return 1;
	}
	char subdir[PATH_MAX];
	char guard_path[PATH_MAX];
	char guard_clofork_path[PATH_MAX];
	char flag_path[PATH_MAX];
	snprintf(subdir, sizeof(subdir), "%s/sub", tmpdir);
	snprintf(guard_path, sizeof(guard_path), "%s/guarded", tmpdir);
	snprintf(guard_clofork_path, sizeof(guard_clofork_path), "%s/guarded_clofork", tmpdir);
	snprintf(flag_path, sizeof(flag_path), "%s/flag_test", tmpdir);
	mkdir(subdir, 0700);
	int dirfd = open(tmpdir, O_RDONLY | O_DIRECTORY);
	int subfd = open(subdir, O_RDONLY | O_DIRECTORY);

	const char *failed[9];
	int nfail = 0;
	int npass = 0;

	if (dirfd < 0 || subfd < 0) {
		if (dirfd >= 0) close(dirfd);
		if (subfd >= 0) close(subfd);
		rmdir(subdir);
		rmdir(tmpdir);
		printf("FAIL abi-probe: open_tmpdir errno=%d (0/9)\n", errno);
		return 1;
	}

#define RUN_CHECK(label, expr) \
	do { \
		if ((expr) == 0) { \
			npass++; \
		} else { \
			failed[nfail++] = (label); \
		} \
	} while (0)

	RUN_CHECK("pipe2", check_pipe2());
	RUN_CHECK("dup3", check_dup3(dirfd));
	RUN_CHECK("fcntl_setfd", check_fcntl_setfd(dirfd));
	RUN_CHECK("fdupfd_clofork", check_fdupfd_clofork(dirfd));
	RUN_CHECK("guarded_clofork", check_guarded_clofork(guard_clofork_path));
	RUN_CHECK("getumask", check_getumask());
	RUN_CHECK("fchflagsat", check_fchflagsat(dirfd));
	RUN_CHECK("fsctlat", check_fsctlat(subfd));
	RUN_CHECK("guarded_ftruncate", check_guarded_ftruncate(guard_path));

	close(subfd);
	close(dirfd);
	unlink(guard_path);
	unlink(guard_clofork_path);
	unlink(flag_path);
	rmdir(subdir);
	rmdir(tmpdir);

	if (nfail == 0) {
		printf("PASS abi-probe: %d/9 checks\n", npass);
		return 0;
	}
	printf("FAIL abi-probe:");
	for (int i = 0; i < nfail; i++) {
		printf("%s%s", i == 0 ? " " : ",", failed[i]);
	}
	printf(" (%d/9)\n", npass);
	return 1;
}
