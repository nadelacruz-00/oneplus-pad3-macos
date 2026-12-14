// SPDX-License-Identifier: BSD-2-Clause-Patent
// sm8750-usb-shell: a login shell for the Mac on Sm8750Dwc3's port 1 (docs/drivers/usb-device-debug.md section 6).
// Runs on the tablet's macOS (a LaunchDaemon, org.erhai.sm8750-usb-shell.plist): opens /dev/sm8750usb (the kernel creates it
// with sm8750-usb-shell=1), starts the shell on a pseudo-terminal and copies bytes both ways. A new shell starts whenever the
// last one exits; /dev/sm8750usb is reopened if it goes away.
//   sm8750-usb-shell [DEVICE [SHELL]]      defaults: /dev/sm8750usb /bin/zsh
// On /dev/sm8750usb it runs only when the kernel was booted with sm8750-usb-shell=1 (the argument that makes the kernel create the
// node): without it, it exits at once with status 0 and its job (KeepAlive SuccessfulExit false) is not started again, so an
// installed profile without the argument has no shell and no polling for the node. Another DEVICE (a test pty) skips the check.
// Waits with select(), never poll(): XNU's poll() is kqueue underneath, and a character device's knote attaches only when its
// cdevsw is marked kqueue-capable (spec_kqfilter, filt_specattach: EINVAL otherwise) or the caller asks NOTE_LOWAT 1, which poll()
// never does; so poll() on /dev/sm8750usb as k27 built it returns POLLNVAL at once, every time. The helper of 2026-11-12 polled and
// took only POLLIN/POLLHUP/POLLERR: it spun at full CPU ("sm8750-usb-shell caught burning CPU", desk-dev 17:27) and never read a byte
// the Mac sent, so the shell got no input and sent nothing back. select() goes to the cdevsw's d_select (selscan, fo_select) for
// any device; Sm8750Dwc3 now also marks its cdevsw kqueue-capable. Host test: test_pianousb_shell.py (a device whose poll() answers
// POLLNVAL, as /dev/sm8750usb's did).
// Build on the Mac (arm64, ad-hoc signed by the linker): clang -O2 -Wall -Wextra -o sm8750-usb-shell sm8750-usb-shell.c
// Installed by configs/userland.toml (tooling/userland/stage.py, docs/userland.md).
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/sysctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>
#include <util.h>

// sm8750-usb-shell=N in kern.bootargs with N not 0 (Sm8750Dwc3 creates /dev/sm8750usb for any nonzero number).
static int shellArgument(void)
{
  char args[2048];
  size_t size = sizeof args - 1;
  if (sysctlbyname("kern.bootargs", args, &size, NULL, 0) != 0) return 0;
  args[size] = 0;
  static const char key[] = "sm8750-usb-shell=";
  for (char *p = args; (p = strstr(p, key)) != NULL; p += sizeof key - 1) {
    if (p != args && p[-1] != ' ') continue;
    return strtoul(p + sizeof key - 1, NULL, 0) != 0;
  }
  return 0;
}

int main(int argc, char **argv)
{
  const char *device = argc > 1 ? argv[1] : "/dev/sm8750usb", *shell = argc > 2 ? argv[2] : "/bin/zsh";
  if (strcmp(device, "/dev/sm8750usb") == 0 && !shellArgument()) {
    fprintf(stderr, "sm8750-usb-shell: no sm8750-usb-shell=1 in the boot arguments: no %s, nothing to do\n", device);
    return 0;
  }
  signal(SIGPIPE, SIG_IGN);
  for (;;) {
    const int fd = open(device, O_RDWR | O_NOCTTY);
    if (fd < 0) {
      sleep(2);
      continue;
    }
    fprintf(stderr, "sm8750-usb-shell: %s open\n", device);
    for (;;) {
      struct winsize ws = {.ws_row = 50, .ws_col = 160};
      int master = -1;
      const pid_t pid = forkpty(&master, NULL, NULL, &ws);
      if (pid < 0) { sleep(1); break; }
      if (pid == 0) {
        setenv("TERM", "xterm-256color", 1);
        setenv("HOME", "/var/root", 0);
        chdir("/var/root");
        execl(shell, shell, "-l", (char *)NULL);
        execl("/bin/sh", "sh", "-l", (char *)NULL);
        _exit(127);
      }
      // Set O_NONBLOCK on the PTY master only. Queued host input can fill XNU's PTY input
      // queue (TTYHOG - 2 = 1022 B in bsd/kern/tty_dev.c ptcwrite); keeping master writes
      // non-blocking lets master reads keep draining t_outq so the shell's tcsetattr(TCSADRAIN)
      // (tty.c ttywait) and stdout writes cannot AB-BA deadlock against a blocked write(master).
      // Keep fd (/dev/sm8750usb) blocking because Sm8750Dwc3 puWrite drops bytes under IO_NDELAY.
      int deviceGone = 0, shellGone = 0;
      const int mflags = fcntl(master, F_GETFL, 0);
      if (mflags < 0 || fcntl(master, F_SETFL, mflags | O_NONBLOCK) < 0) {
        fprintf(stderr, "sm8750-usb-shell: fcntl(master, O_NONBLOCK): %s\n", strerror(errno));
        deviceGone = 1;
      }
      static const char banner[] = "\r\nERHAI_USB_SHELL_READY\r\nsm8750-usb-shell: a new shell on the tablet (exit starts another)\r\n";
      char toMaster[4096], toDev[4096];
      _Static_assert(sizeof banner - 1 <= sizeof toDev, "banner fits in toDev");
      size_t toMasterOff = 0, toMasterLen = 0;
      size_t toDevOff = 0, toDevLen = sizeof banner - 1;
      memcpy(toDev, banner, toDevLen);
      if (fd >= FD_SETSIZE || master >= FD_SETSIZE) deviceGone = 1;   // never with launchd's few descriptors
      while (!deviceGone && (!shellGone || toDevOff < toDevLen)) {
        fd_set r, w;
        FD_ZERO(&r);
        FD_ZERO(&w);
        if (!shellGone && toMasterOff == toMasterLen) FD_SET(fd, &r);
        if (!shellGone && toDevOff == toDevLen) FD_SET(master, &r);
        if (!shellGone && toMasterOff < toMasterLen) FD_SET(master, &w);
        if (toDevOff < toDevLen) FD_SET(fd, &w);
        const int n = select((fd > master ? fd : master) + 1, &r, &w, NULL, NULL);
        if (n < 0) {
          if (errno == EINTR) continue;
          fprintf(stderr, "sm8750-usb-shell: select: %s: %s reopened\n", strerror(errno), device);
          deviceGone = 1;   // a descriptor went bad: start again from the open
          break;
        }
        if (FD_ISSET(fd, &w)) {
          const ssize_t k = write(fd, toDev + toDevOff, toDevLen - toDevOff);
          if (k > 0) {
            toDevOff += (size_t)k;
            if (toDevOff == toDevLen) toDevOff = toDevLen = 0;
          } else if (k == 0 || (errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK)) {
            deviceGone = 1;
            break;
          }
        }
        if (!shellGone && FD_ISSET(master, &r)) {
          const ssize_t k = read(master, toDev, sizeof toDev);
          if (k > 0) {
            toDevOff = 0;
            toDevLen = (size_t)k;
          } else if (k == 0 || (errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK)) {
            shellGone = 1;   // the shell exited
          }
        }
        if (!shellGone && FD_ISSET(fd, &r)) {
          const ssize_t k = read(fd, toMaster, sizeof toMaster);
          if (k > 0) {
            toMasterOff = 0;
            toMasterLen = (size_t)k;
          } else if (k == 0 || (errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK)) {
            deviceGone = 1;
            break;
          }
        }
        if (!shellGone && toMasterOff < toMasterLen && (FD_ISSET(master, &w) || FD_ISSET(fd, &r))) {
          const ssize_t k = write(master, toMaster + toMasterOff, toMasterLen - toMasterOff);
          if (k > 0) {
            toMasterOff += (size_t)k;
            if (toMasterOff == toMasterLen) toMasterOff = toMasterLen = 0;
          } else if (k < 0 && errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK) {
            shellGone = 1;
          }
        }
      }
      close(master);
      kill(pid, SIGHUP);
      waitpid(pid, NULL, 0);
      if (deviceGone) break;
    }
    close(fd);
    sleep(1);
  }
}
