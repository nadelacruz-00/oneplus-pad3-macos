<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
# erhai-migrate: Phase 4 kit (prepare Ubuntu for the macOS install)

This kit prepares themojoman's Ubuntu (kernel `7.3.6-sm8750-themojoman`, partitions #17 `linux` and #18
`data`, booted by Mu-Silicium + rEFInd + a UKI) for two things. It does this in one step, without breaking
the current boot.

- After the macOS install (layout `linux-macos`), the same rootfs is restored file by file onto `linux_rootfs`
  and `linux_data`, and the port's **UniXNU** menu boots it with its `type="linux"` entry.
- From then on, kernel upgrades keep working.

**You run it on the tablet as root.** Nothing else runs it for you. `check` is read-only. `apply` and
`revert` change files in the root filesystem only. No step writes the GPT, any partition other than `/`, the
ESP, rEFInd or SDAM.

```
erhai-migrate [check|apply|revert|status] [--root DIR] [--accept-unverified-sdam]
```

## Where UniXNU looks (from the port source, v0.6.1, `lab/opd2415` 7eebf9d)

| What | Value | Source |
|---|---|---|
| Entry | `type = "linux"`, `volume = "linux_rootfs"`, `path = /boot/erhai/vmlinuz`, `initrd = /boot/erhai/initrd.img`, `dtb = /boot/erhai/dtb`, `args_file = /boot/erhai/cmdline` | `~/erhai-build/out/bundle-linux-macos/unixnu.toml:25-33`, `boot/menu/config.py:36,47-54` |
| Filesystem | ext4 on the GPT partition named exactly `linux_rootfs` with the Linux type GUID, read by `Ext4Dxe.efi` | `firmware/ufs-loader/EspVolume.c:116-131`, `unixnu.toml:15-17` |
| A/B | `/boot/erhai` is a symlink to `erhai.a` or `erhai.b`. The inactive slot is written and fsynced, the link is flipped atomically, then `EXT4_IOC_CHECKPOINT` runs | `tools/boot-switch/linux/stage-uefi-linux:127-158,111-124` |
| Kernel format | uncompressed arm64 `Image` with a PE/COFF EFI stub (`ARMd`, `MZ`, machine 0xaa64). It is started by `LoadImage`/`StartImage`, with the cmdline as `LoadOptions` | `stage-uefi-linux:52-61`, `unixnu-boot-manager.patch` (Boot.c hunk) |
| Menu inventory | Ubuntu is shown only if all four files exist | `firmware/boot-manager/ErhaiBootBridge.c:327-332`, `BootHandoff.h:318-320` |
| FDT | UniXNU loads `dtb`, adds 64 KiB slack, transplants `/hypervisor`, `/ddr-regions` and `/memory` from the ABL FDT, and sets `/chosen/erhai,installed-os` | `LinuxFdtTransplant.h:99-143`, `ErhaiBootBridge.c:111-127`, UniXNU `Inject.c:21,390-430` |

## What `apply` changes

| Path | Change | Why |
|---|---|---|
| `/etc/fstab` | `/`: `PARTLABEL=linux` becomes `UUID=<current root fs UUID>`. `/home` keeps `UUID=<HOME_FS_UUID>` (the `data` filesystem). An active esp/`/boot/efi` line would be commented out. In the reference it is already commented out. | A filesystem UUID works on `linux`/`data` now, and on `linux_rootfs`/`linux_data` after a restore with `mkfs.ext4 -U` (RESTORE.md). `PARTLABEL=linux_data` would break the current boot. |
| `/boot/erhai.a/{vmlinuz,initrd.img,dtb,cmdline}` + `/boot/erhai -> erhai.a` | **new**, published by `erhai-uefi publish` | The files UniXNU reads. They go into the final backup, so the restore brings them along. |
| `/usr/lib/erhai-migrate/erhai-uefi` | new | The publisher, the SDAM read and the systemd guard (Python stdlib only). |
| `/etc/erhai-migrate/uefi.conf` | new; never overwritten later | root spec, cmdline, initrd mode, RTC target, optional kernel pin. |
| `/etc/erhai-migrate/identity.env` | new | Filesystem UUIDs, labels and features to recreate at restore. |
| `/etc/kernel/postinst.d/zz-erhai-uefi`, `/etc/kernel/postrm.d/zz-erhai-uefi` | new | Republishes on `linux-image-*` / installkernel installs and removals. |
| `/etc/dpkg/dpkg.cfg.d/erhai-uefi` | new (`post-invoke=`) | themojoman's `oneplus-erhai-linux-7.3` postinst **does not run `/etc/kernel/postinst.d`**. It only builds the rEFInd UKI. This hook republishes after every dpkg run (apt or `dpkg -i`). It does nothing when nothing changed, and it never fails dpkg. |
| `/usr/bin/boot-switch`, `/usr/lib/erhai/boot-switch/*`, `/usr/lib/erhai/switch/ubuntu-set.d/50-erhai-uefi`, `erhai-boot-healthy.service`, `erhai-boot-inventory.service` (+ `.wants` links), polkit policy, 2 desktop files | new | The port's `tools/boot-switch/linux/install`, run with `DESTDIR=<temp dir>` and then copied in through the kit's backup and manifest. This is PLAN.md Phase 4 step 3. The binary is built on the tablet from `port/` with `build.py --host`. |
| `/etc/systemd/system/erhai-boot-healthy.service.d/10-erhai-migrate.conf` | new | See "current boot" below. |
| `/etc/systemd/system/erhai-rtc-sync.service.d/10-erhai-migrate.conf` | new | `ExecCondition` guard for the RTC store. |

These are **not changed**: `/boot/vmlinuz-*`, `/boot/dtb-*`, the UKIs `/boot/*.efi`, themojoman's UKI builder
(the `oneplus-erhai-linux-7.3` maintainer scripts), `/usr/local/sbin/erhai-rtc-sync.py`, rEFInd, the ESP,
the GPT and SDAM2.

Every file that `apply` changes is first copied to `/var/lib/erhai-migrate/backup/<timestamp>/`. The
manifest `/var/lib/erhai-migrate/manifest.json` records what was created and what was modified. Running
`apply` again changes nothing (no new backup, no A/B flip). `revert` restores the originals from the first
backup, removes created files, directories and the published set, and moves the manifest and backups to
`/var/lib/erhai-migrate/reverted-<timestamp>/`.

## Design decisions

**The kernel set** (`erhai-uefi publish`)
- `vmlinuz`: `/boot/vmlinuz-<kver>` is gzip. It is decompressed and checked with the port's EFI-stub rules.
  The result is byte-identical to the UKI's `.linux` section.
- `dtb`: `/boot/dtb-<kver>`, with the RTC cell moved (below). The shipped file stays as it is, because the
  UKI and the current boot need the cell at 0x50.
- `initrd.img`: a 512-byte cpio that holds only `TRAILER!!!`. Today's UKI has **no initrd** (its sections are
  `.linux .dtb .cmdline .uname .osrel`, and the postinst passes no `--initrd`). UniXNU still needs the file to
  list Ubuntu. An empty initramfs has no `/init`, so the kernel mounts `root=` itself, exactly as it does
  today. `INITRD=dracut` in `uefi.conf` would publish `/boot/initrd.img-<kver>` instead. That path is untested
  on this tablet.
- `cmdline`: `root=PARTLABEL=linux_rootfs` followed by themojoman's UKI arguments, copied verbatim from the
  package postinst. `check` compares them with the newest UKI's `.cmdline`. Without an initramfs, only
  `PARTLABEL=`, `PARTUUID=` and `/dev/...` work in `root=` (the kernel Image contains the `PARTLABEL=` parser).
  `linux_rootfs` is guaranteed whenever UniXNU can boot at all.
- Kernel choice: the newest `<kver>` that has both `/boot/vmlinuz-<kver>` and `/boot/dtb-<kver>`, unless
  `KVER=` pins one. Change detection uses content hashes, so a rebuild with the same release string
  (`+b6` → `+b7`) is published too.
- A/B: same layout and order as the port's `publish_boot_files` (a test checks they produce identical trees).
  The previous set stays in the other slot. UniXNU has **no automatic fallback** to it.
  `erhai-uefi rollback` flips to it by hand and holds it, but it only helps while Ubuntu still boots.
- It fails closed. Any unexpected DTB shape, a non-PE kernel, or a missing file means the old set stays,
  `/var/lib/erhai-migrate/PUBLISH-FAILED` is written, and `erhai-uefi status` exits 1.

**The RTC cell** (`rtc-offset@50` → `rtc-offset@bc`)
- themojoman's DTB has `/soc@0/spmi@c400000/pmic@0/nvram@7100/rtc-offset@50 { reg = <0x50 0x04>; }`, used as
  nvmem cell `offset` by `rtc@6100`. 0x50..0x57 is the port's Stage 0 mailbox (`board.toml:635-641`).
- 0xbc is not a free byte picked at random. It is **the port's own RTC offset cell**: `board.toml:385-387`
  `[rtc] sdam_offset = 0xbc`, "Linux sm8750-erhai.dts: pmk8550_sdam_2 rtc-offset@bc". XNU writes the same
  4-byte little-endian "UTC − counter" value there
  (`kernel/patches/xnu-12377.121.6/local/arm64-keep-a-time-set-in-the-PMIC-RTC-s-offset-cell.patch:148-173`).
  After the move, macOS and Ubuntu share one battery-backed clock. 0xbc..0xbf does not overlap the mailbox
  (0x50..0x57), the stage marker (0x70..0x71), the s2idle telemetry (0x68..0x6f), the reboot reason (0x48) or
  the stock/reserved set (`tools/boot-hook.py:41-42`). It ends at 0xbf. That is the end of the window
  *if* SDAM_SIZE (byte 0x44 = 0x04) counts 32-byte units. This is an assumption of this kit, not a port
  source. The port itself places stock DT cells up to 0xa2 and the upstream Linux cell at 0xbc
  (`tests/boot/test_boot_hook.py:406-407`).
- The change is an in-place, same-size edit: `reg` 0x50 → 0xbc, and the node name `@50` → `@bc`. The phandle
  and the consumer stay as they are, and `/__symbols__` is updated if present. A DTS diff shows exactly the
  two lines `rtc-offset@bc {` and `reg = <0xbc 0x04>;`. `fdtget` confirms `reg = bc 4`, `phandle = ef`, and
  that `rtc@6100 nvmem-cells = ef`. `fdtput` cannot rename a node, so the edit is done in Python. The test
  suite checks it with `dtc` and `fdtget`.
- Only two input shapes are accepted: `<0x50 4>` named `rtc-offset@50` and referenced as `offset` (it is
  moved), or `<0xbc 4>` (passed through). Anything else is refused.
- `erhai-rtc-sync.py` has no offset of its own. It calls `RTC_SET_TIME`, and the kernel writes the DT cell.
  So "the matching change" is the moved DTB plus an `ExecCondition` drop-in. That drop-in skips the store
  only if UniXNU booted a DTB whose cell is still inside the mailbox. Under rEFInd nothing changes.
- The SDAM2 gate, read-only, through `/sys/bus/nvmem/devices/spmi_sdam*/nvmem`. It is selected like
  `boot-switch.c:344-385`: `of_node` ends in `pmic@0/nvram@7100` and byte 0x44 == 0x04.
  - The first `apply` requires 0xbc..0xbf to read as **all zero**. Non-zero refuses, with no override.
  - A short read (the sysfs file may end at 0x7f, see `board.toml:636`) is **UNVERIFIED** and refuses,
    unless `--accept-unverified-sdam` is given. That choice is recorded in the manifest.
  - Later `apply` runs, and every kernel publish, do not test those bytes again. Once Ubuntu or macOS keep the
    clock there, they are legitimately non-zero.

**The current boot keeps working**
- rEFInd still boots the unchanged UKIs: `root=PARTLABEL=linux`, the DTB with the cell at 0x50, the same
  kernel.
- fstab `UUID=` lines resolve now, exactly as `PARTLABEL=linux` did.
- `erhai-boot-healthy.service` runs `boot-switch clear-attempts`. That writes the mailbox guard bytes
  +2..+7 = **0x52..0x57** (`handoff.h:75-77`), which overlap themojoman's live RTC offset at 0x50..0x53. So
  the drop-in adds `ConditionPathExists=/proc/device-tree/chosen/erhai,installed-os` (only UniXNU sets it,
  `ErhaiBootBridge.c:122`) and `ExecCondition=erhai-uefi rtc-guard --for healthy`. Under rEFInd it is
  skipped.
- `erhai-boot-inventory.service` and the desktop launchers are inert until that property exists.
- **Do not run `boot-switch next|clear-attempts` by hand before the macOS install.** Under the current boot
  it would overwrite the RTC offset bytes.
- Deviation from PLAN.md 4.2: the UKI is **not** rebuilt with `root=PARTLABEL=linux_rootfs`. Before the
  install that would make it unbootable, and after the install nothing boots the UKI. themojoman's postinst
  takes the root label from the partition backing `/`, so any kernel upgrade after the restore builds its UKI
  with `linux_rootfs` by itself.

## Order of operations

1. **[W]** `tools/snapshot-port.sh` captures the port sources in `port/` (commit in `port/SNAPSHOT`; the
   OPD2415 bring-up used `7eebf9d`). Copy the whole `ubuntu-migrate/` folder to the tablet, for example through the SSD.
2. **[T] read-only:** `sudo ./erhai-migrate` (check). Read every `WARN` and `BLOCK`. Things to note:
   - the root fs UUID that is about to go into fstab
   - the SDAM2 bytes
   - the fstab diff
   - the PLAN lines
3. **[T] [NEEDS USER OK]:** `sudo ./erhai-migrate apply`. Copy the printed `identity.env` to the SSD.
4. **[T] [NEEDS USER OK]:** reboot through rEFInd, keeping the default UKI entry. Check that:
   - Ubuntu boots, and `/` and `/home` are mounted (`findmnt / /home`)
   - `systemctl status erhai-boot-healthy` says *skipped* (condition)
   - `sudo ./erhai-migrate status` exits 0 (`/usr/lib/erhai-migrate/erhai-uefi status` gives the details)
5. **[T]** Take the final backup per `UBUNTU-BACKUP.md` §4. It must contain `/boot/erhai*` and
   `/etc/erhai-migrate/identity.env`. Then run §5 (second copy in WSL).
6. Phase 5 (wipe, install, first macOS boot). Then **restore** per `RESTORE.md`, which needs
   `mkfs.ext4 -U` for both UUIDs.
7. **[T]** First Ubuntu boot from the UniXNU menu. Run the checks in `RESTORE.md` §6.

**Required pre-install rehearsal [T] [NEEDS USER OK]** (between steps 4 and 5). `status` stays NOT READY
until the SDAM2 gate is recorded. The rehearsal proves that 0xbc..0xbf is unused (all zero) before anything
writes there, and that themojoman's kernel accepts the moved cell and the empty initramfs. Build one lab UKI
from the published set, with every RTC-offset writer masked, and boot it once from rEFInd **without network**:

```sh
sudo ukify build --linux /boot/erhai/vmlinuz --initrd /boot/erhai/initrd.img --devicetree /boot/erhai/dtb \
  --efi-arch aa64 --output /boot/7.3.6-rtcbc-test.efi --cmdline "root=PARTLABEL=linux \
  $(cut -d' ' -f2- /boot/erhai/cmdline) systemd.mask=erhai-rtc-sync.service systemd.mask=erhai-rtc-sync.timer \
  systemd.mask=systemd-timesyncd.service"
```

In that boot run `sudo ./erhai-migrate verify-sdam`:
- **ZERO**: the gate is recorded and the target is free.
- **NONZERO**: something else uses 0xbc. Do not wipe; `revert` and rethink the target.
- **UNVERIFIED / INCONCLUSIVE**: nothing is recorded; fix what it names and repeat.

Also check `ls /sys/class/rtc/`, `sudo hwclock -r` and `dmesg | grep -i -e nvmem -e rtc`. Then reboot into the
default UKI, delete the test `.efi`, and check that rEFInd's default entry did not move to it.
`sudo ./erhai-migrate status` must now say READY. Only then take the final backup (step 5).

## Risks

- **themojoman's kernel has never been started by the port's UEFI.** Before the wipe, `fastboot boot`
  diagnostics only prove XNU (Gate B).
  - Under UniXNU the display arrives in the state UniXNU leaves it in. The port's own Ubuntu kernels must
    declare `abl_display_handover` (`stage-uefi-linux:174-178`).
  - The memory map comes from the EFI memory map, the same as under Mu-Silicium.
  - **Blocker today: themojoman's 7.3.6 kernel has no Gunyah watchdog driver** (IKCONFIG
    `CONFIG_GUNYAH_WATCHDOG` not set; the `gunyah-wdt` string is only qcom_scm's device registration, and the
    rootfs has no such module). The port's boot image arms the Gunyah watchdog (30 s bark / 32 s bite) and UniXNU
    hands off with it running, so this kernel would be reset about 32 s after every UniXNU boot. `check` reports it
    as a WIPE item. Needs a kernel with `CONFIG_GUNYAH_WATCHDOG=y` (themojoman rebuild or request) before the wipe.
    How to build it on the tablet: [WATCHDOG-KERNEL.md](WATCHDOG-KERNEL.md) (done in the lab on 2026-12-08).
  - If Ubuntu does not come up under UniXNU, macOS is unaffected, but Ubuntu needs a different boot
    (`type="efi"` UKI entry, PLAN.md 5.5) or kernel work.
- **The SDAM read at 0xbc may be UNVERIFIED** (sysfs window). If the kernel's nvmem core refused a cell
  beyond the device size, `rtc-pm8xxx` would fail to probe under UniXNU, and Ubuntu would boot without a
  hardware clock. The upstream OPD2413 DTS uses the same cell (`tests/boot/test_boot_hook.py:406-407`). The
  rehearsal above proves it before the wipe.
- **Stale bytes 0x50..0x53**: the restored system no longer writes there, but they hold the last Ubuntu offset
  until Stage 0, macOS or `clear-attempts` rewrite them. Stage 0 accepts only complement pairs
  (`handoff.h:257-297`): a pair is valid only if the second byte is the bitwise complement of the first,
  and an invalid pair decodes as no request and a zero counter. A random offset has about a 1/256 chance per
  pair to look valid. `check` prints the live bytes 0x50..0x57, so you can check the real value.
- **No automatic kernel fallback in UniXNU.** A kernel that publishes cleanly but does not boot leaves Ubuntu
  unbootable until it is fixed from outside (macOS cannot write ext4). Kernel upgrades are rare. Consider
  adding a second `unixnu.toml` entry after the install (open question).
- The dpkg post-invoke runs after every dpkg run. The fast path hashes `vmlinuz` and the dtb (about 17 MB);
  a real publish decompresses and writes about 46 MB.
- `apply` builds `boot-switch` with the tablet's gcc and `-Werror`. A newer gcc may warn. If so, `check`
  says BLOCK: pass a prebuilt binary with `BOOT_SWITCH_BIN=`.
- `/home` is `nofail`. Restoring without the right UUID gives a silent empty `/home` (RESTORE.md §5).

## Revert

`sudo ./erhai-migrate revert` restores the pre-apply originals, removes everything apply created (including
`/boot/erhai*`), runs `systemctl daemon-reload`, and keeps the manifest and backups in
`/var/lib/erhai-migrate/reverted-<timestamp>/`. After a revert, the final backup must be taken again if it
was taken after apply.

## Tests (offline, on the build PC)

```sh
tools/snapshot-port.sh                       # port/ is generated, not committed
ERHAI_MIGRATE_REF=<extracted reference root> tests/run-tests.sh
```

The reference root is `./etc`, `./boot` and `./usr` extracted from your own pre-Phase-4 `rootfs.tar.zst`. It is
personal data: keep it out of the repository (`tests/ref-root/` is ignored). Without it, the fixture tests skip.

The tests copy the reference root and add fake `sys/bus/nvmem` and `proc/device-tree` nodes and a fake
identity probe (`ERHAI_MIGRATE_PROBE`). They then run `check`, `apply` (twice), the kernel hooks, the dpkg
path, `rollback` and `revert`. Covered:

- the DTB edit, checked with `dtc` and `fdtget`
- the negative SDAM cases (non-zero, short read, wrong header)
- the bad-DTB fail-closed path
- the systemd guard matrix
- a revert that leaves the tree identical to the pristine copy
- a failed apply that stays revertable
- `dpkg` itself parsing the `dpkg.cfg.d` file, with a negative control
- deterministic `boot-switch` builds, so a second apply stays a no-op
- the RESTORE.md `mkfs.ext4` line on a file image, checked with real `blkid`/`tune2fs` output

`shellcheck` is used when it is installed; otherwise only `sh -n` runs.
