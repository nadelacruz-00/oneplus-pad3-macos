<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
# Build the Ubuntu kernel with the Gunyah watchdog driver

UniXNU starts Linux with the Gunyah watchdog armed (30 s bark, 32 s bite). TheMojoMan's 7.3.6 kernel has
`# CONFIG_GUNYAH_WATCHDOG is not set`. Without the driver, Ubuntu resets approximately 32 s after each UniXNU boot.
`erhai-migrate check` shows this as a `WIPE` item.

This procedure builds the same kernel again with one change: `CONFIG_GUNYAH_WATCHDOG=y`. It was done on the lab
tablet on 2026-12-08, on the tablet itself (8 cores, 16 GB RAM). The build took approximately 13 minutes.

The built-in driver stops the watchdog when it probes (`drivers/watchdog/gunyah_wdt.c`, `gunyah_wdt_probe()` calls
`gunyah_wdt_stop()`). Because the driver is built in, it probes early in the boot, before the 32 s bite.

## 1. Find the source of the running kernel (read-only)

```sh
dpkg-query -W oneplus-erhai-linux-7.3          # for example 7.3.6-sm8750-themojoman+b6
zcat /proc/config.gz | grep -E 'CONFIG_LOCALVERSION=|GUNYAH'
```

The lab used branch `erhai/7.3.6` of <https://github.com/TheMojoMan/oneplus-erhai-linux>, commit `6c1fca60196`. That
is the source of the `+b6` package. Use the commit that matches your installed package.

## 2. Make a separate work tree

Use a git worktree, so that your other kernel checkouts do not change:

```sh
cd ~/Development/oneplus-erhai-linux            # a clone of TheMojoMan/oneplus-erhai-linux
git fetch origin
git worktree add --detach ../oneplus-erhai-linux-wdt origin/erhai/7.3.6
cd ../oneplus-erhai-linux-wdt
```

## 3. Add the option and compare the configuration

`build-kernel.sh` merges `kernel-build-files/extra.config` into `erhai_defconfig`. Add the option there:

```sh
printf '\n# UniXNU starts Linux with the Gunyah watchdog armed\nCONFIG_GUNYAH_WATCHDOG=y\n' \
  >> kernel-build-files/extra.config
```

Generate the configuration the same way as the build script. Then compare it with the running kernel:

```sh
export ARCH=arm64
make erhai_defconfig
scripts/kconfig/merge_config.sh -m .config kernel-build-files/extra.config
make olddefconfig
zcat /proc/config.gz > /tmp/running.config
scripts/diffconfig /tmp/running.config .config
```

The only real change must be `GUNYAH_WATCHDOG n -> y`. If `rustc` is installed, `RUSTC_*` detection lines can also
show. They do not enable Rust.

## 4. Build the package

```sh
NO_PULL=1 JOBS=$(nproc) ./build-kernel.sh > build-wdt.log 2>&1
```

The result is `oneplus-erhai-linux-7.3_<kernelrelease>+b<N+1>_arm64.deb` in the work tree. The kernel release
string does not change, so the modules path does not change.

Check the package before you install it:

```sh
D=$(ls oneplus-erhai-linux-7.3_*_arm64.deb)
mkdir -p /tmp/wdt && dpkg-deb -x "$D" /tmp/wdt
zcat /tmp/wdt/boot/vmlinuz-* > /tmp/wdt/Image
scripts/extract-ikconfig /tmp/wdt/Image | grep GUNYAH       # CONFIG_GUNYAH_WATCHDOG=y
cmp /tmp/wdt/boot/dtb-* /boot/dtb-$(uname -r) && echo "dtb unchanged"
```

## 5. Keep a rollback package

Download the package that is installed now. Then you can go back without the network:

```sh
mkdir -p rollback && cd rollback
apt download oneplus-erhai-linux-7.3=<installed version>
cd ..
```

## 6. Install [writes to tablet]

```sh
sudo dpkg -i oneplus-erhai-linux-7.3_*+b<N+1>_arm64.deb
```

- The package postinst writes a new UKI `/boot/<version>-b<N+1>.efi`. It does not delete the old UKIs. They stay
  in the rEFInd menu as rollback entries.
- Both packages use the same modules folder. Thus the old UKI starts with the new modules. Only one built-in driver
  is different and `CONFIG_MODVERSIONS` is not set, so this is expected to work. It was not tested.
- dpkg can show `unable to delete old directory '/usr/lib/modules/...': Directory not empty`. This comes from the
  `/lib` → `/usr/lib` link. The module files are still there and the package owns them.
- A module that you built by hand in `/lib/modules/<release>/extra/` is kept, because no package owns it.

If `erhai-migrate apply` has already run, its kernel hook publishes the new kernel to `/boot/erhai`. If not, run
`apply` after the install. Either order is correct.

## 7. Check after the reboot

```sh
uname -v                                        # the build time of your package
zcat /proc/config.gz | grep GUNYAH              # CONFIG_GUNYAH_WATCHDOG=y
ls /sys/bus/platform/drivers/ | grep gunyah     # gunyah-wdt
ls /dev/watchdog0
sudo python3 /usr/lib/erhai-migrate/erhai-uefi kconfig
sudo python3 ./erhai-migrate check              # the watchdog WIPE item is gone
```

If the new kernel does not start, select the previous UKI in rEFInd. To go back fully, install the package in
`rollback/` with `sudo dpkg -i`.

## 8. Clean up

`make clean` in the work tree reduces it from approximately 4.7 GB to 2.0 GB. Keep the `.deb`, the rollback
`.deb`, `build-wdt.log` and a copy of `.config`. `/home` must fit in `linux_data` (approximately 163 GiB) at the
restore, so remove what you do not need before the final backup.
