#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Offline tests for erhai-migrate: check / apply / revert against a COPY of the extracted reference
rootfs, with fake sysfs nvmem and /proc/device-tree nodes. Never touches the live system.

Environment:
  ERHAI_MIGRATE_REF       reference root: ./etc, ./boot and ./usr extracted from a pre-Phase-4 rootfs.tar.zst
                          (default: tests/ref-root; without it every fixture test is skipped)
  ERHAI_MIGRATE_DTC_ROOT  optional unpacked device-tree-compiler (usr/bin/dtc, fdtget) for the DTS diff
                          (default: tests/dtc-root)
  ERHAI_MIGRATE_TESTDIR   where fixtures are built (default: a fresh dir under $TMPDIR, removed at the end)
  ERHAI_MIGRATE_KEEP=1    keep the fixtures (default: each test removes its own; peak use is ~0.3 GB)
"""
import gzip
import hashlib
import importlib.machinery
import importlib.util
import json
import os
from pathlib import Path
import runpy
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

sys.dont_write_bytecode = True  # keep the kit directory free of __pycache__
KIT = Path(__file__).resolve().parents[1]
TOOL = KIT / "erhai-migrate"
UEFI = KIT / "payload/usr/lib/erhai-migrate/erhai-uefi"
REF = Path(os.environ.get("ERHAI_MIGRATE_REF", KIT / "tests/ref-root"))
REF_DPKG = REF.parent / "ubuntu-root/var/lib/dpkg/info"
DTC_ROOT = Path(os.environ.get("ERHAI_MIGRATE_DTC_ROOT", KIT / "tests/dtc-root"))
KVER = "7.3.6-sm8750-themojoman"
ROOT_UUID = "6a1d3c2e-0b7e-4f55-9a3e-1c2d3e4f5a6b"


def ref_home_uuid():
    """The /home filesystem UUID that the reference root's fstab mounts; apply keeps that line unchanged."""
    try:
        for line in (REF / "etc/fstab").read_text().splitlines():
            field = line.split()
            if len(field) >= 2 and field[1] == "/home" and field[0].startswith("UUID="):
                return field[0][len("UUID="):]
    except OSError:
        pass
    return "00000000-0000-4000-8000-000000000000"


HOME_UUID = ref_home_uuid()
SDAM_OF = "../../../../firmware/devicetree/base/soc@0/spmi@c400000/pmic@0/nvram@7100"
STATE = "var/lib/erhai-migrate"


def load_uefi():
    loader = importlib.machinery.SourceFileLoader("erhai_uefi_t", str(UEFI))
    spec = importlib.util.spec_from_loader("erhai_uefi_t", loader)
    mod = importlib.util.module_from_spec(spec)
    loader.exec_module(mod)
    return mod


U = load_uefi()


def tree(root, exclude=(STATE,)):
    out = {}
    root = Path(root)
    for dirpath, dirnames, filenames in os.walk(root):
        rel_dir = os.path.relpath(dirpath, root)
        if any(rel_dir == e or rel_dir.startswith(e + "/") for e in exclude):
            dirnames[:] = []
            continue
        for name in dirnames + filenames:
            p = Path(dirpath) / name
            rel = str(p.relative_to(root))
            if any(rel == e or rel.startswith(e + "/") for e in exclude):
                continue
            st = p.lstat()
            if p.is_symlink():
                out[rel] = ("l", os.readlink(p))
            elif p.is_dir():
                out[rel] = ("d", st.st_mode & 0o7777)
            else:
                out[rel] = ("f", st.st_mode & 0o7777, hashlib.sha256(p.read_bytes()).hexdigest())
    return out


# The real SDAM2 sysfs file ends at 0x7f (board.toml:397,636; tools/read-sleep-forensics.py:17-18), so
# 0xbc is unreadable through it. FULL models a hypothetical kernel that exposes the window up to 0xbf.
REAL_NVMEM = 0x80
FULL_NVMEM = 0xC0
MASKED_CMDLINE = ("root=PARTLABEL=linux rootwait rw systemd.mask=erhai-rtc-sync.service "
                  "systemd.mask=erhai-rtc-sync.timer systemd.mask=systemd-timesyncd.service")


def nvmem_bytes(size=REAL_NVMEM, header=0x04, target=b"\0\0\0\0"):
    b = bytearray(size)
    b[0x40:0x42] = b"\x10\x01"           # REGISTER_MAP_ID/VERSION (anything)
    if size > 0x44:
        b[0x44] = header
    b[0x48] = 0x02
    b[0x50:0x54] = struct.pack("<I", 1_765_000_000)  # themojoman's live RTC offset
    if size >= 0xC0:
        b[0xBC:0xC0] = target
    return bytes(b)


def dt_to_dir(blob, dst, only_prefixes=("/chosen", "/soc@0/spmi@c400000/pmic@0")):
    fdt = U.Fdt(blob)
    for node in fdt.order:
        if node.path != "/" and not any(node.path == p or node.path.startswith(p + "/") for p in only_prefixes):
            continue
        d = Path(dst) / node.path.lstrip("/")
        d.mkdir(parents=True, exist_ok=True)
        for name in node.props:
            (d / name).write_bytes(fdt.prop(node, name))


def set_ikconfig(img, value):
    """Rewrite CONFIG_GUNYAH_WATCHDOG in the Image's IKCONFIG blob (same size, zero padded)."""
    import zlib
    img = bytearray(img)
    i, j = img.find(b"IKCFG_ST") + 8, img.find(b"IKCFG_ED")
    text = zlib.decompressobj(31).decompress(bytes(img[i:j]))
    text = text.replace(b"# CONFIG_GUNYAH_WATCHDOG is not set", b"CONFIG_GUNYAH_WATCHDOG=" + value)
    blob = gzip.compress(text, compresslevel=9, mtime=0)
    assert len(blob) <= j - i
    img[i:j] = blob + bytes(j - i - len(blob))
    return bytes(img)


def keep():
    return os.environ.get("ERHAI_MIGRATE_KEEP") == "1"


def tearDownModule():
    if Fixture.base and not keep() and not os.environ.get("ERHAI_MIGRATE_TESTDIR"):
        shutil.rmtree(Fixture.base, ignore_errors=True)


class Fixture:
    """A writable copy of the reference root plus fake /sys, /proc and probe data."""
    pristine = None
    base = None
    boot_switch_bin = None
    made = []

    @classmethod
    def setup(cls):
        if cls.pristine:
            return
        if not (REF / "etc/fstab").is_file():
            raise unittest.SkipTest(f"reference root {REF} not found (set ERHAI_MIGRATE_REF)")
        cls.base = Path(os.environ.get("ERHAI_MIGRATE_TESTDIR") or tempfile.mkdtemp(prefix="erhai-migrate-test."))
        pristine = cls.base / "pristine"
        if pristine.exists():
            shutil.rmtree(pristine)

        def ignore(d, names):
            # keep one UKI (cmdline comparison); the other three are 46 MB copies of the same thing
            if Path(d) == REF / "boot":
                return [n for n in names if n.endswith(".efi") and n != "7.3.6-b6.efi"]
            return []
        shutil.copytree(REF, pristine, symlinks=True, ignore=ignore)
        if REF_DPKG.is_dir():
            dst = pristine / "var/lib/dpkg/info"
            dst.mkdir(parents=True, exist_ok=True)
            for f in REF_DPKG.glob("oneplus-erhai-linux-*"):
                shutil.copy2(f, dst / f.name)
        (pristine / f"usr/lib/modules/{KVER}").mkdir(parents=True)
        (pristine / f"usr/lib/modules/{KVER}/modules.dep").write_text("")
        cls.pristine = pristine
        # one boot-switch build shared by most tests (test_boot_switch_build_path builds again)
        out = cls.base / "boot-switch"
        subprocess.run([sys.executable, str(KIT / "port/tools/boot-switch/build.py"), "--host", str(out),
                        str(KIT / "port/boards/erhai/board.toml")], check=True)
        cls.boot_switch_bin = out

    @classmethod
    def make(cls, name, nvmem=None, header=0x04, installed_os=False, dtb=None, post_install=False,
             cmdline="root=PARTLABEL=linux rootwait rw", cell_bytes=b"\0\0\0\0"):
        """cell_bytes: what the per-cell sysfs file returns when the live cell lies beyond the nvmem file."""
        cls.setup()
        root = cls.base / name
        if root.exists():
            shutil.rmtree(root)
        cls.made.append(root)
        shutil.copytree(cls.pristine, root, symlinks=True)
        blob = dtb or (root / f"boot/dtb-{KVER}").read_bytes()
        info = U.dtb_inspect(blob)["rtc"]
        dev = root / "sys/bus/nvmem/devices"
        for idx, of, hdr in ((0, "../../../../firmware/devicetree/base/soc@0/spmi@c400000/pmic@0/nvram@7000", 0x04),
                             (1, SDAM_OF, header)):
            d = dev / f"spmi_sdam{idx}"
            d.mkdir(parents=True)
            os.symlink(of, d / "of_node")
            data = nvmem if (idx == 1 and nvmem is not None) else nvmem_bytes(header=hdr)
            (d / "nvmem").write_bytes(data)
            if idx == 1 and info and info.get("offset") is not None:
                off, ln = info["offset"], info["length"]
                (d / "cells").mkdir()
                (d / "cells" / f"rtc-offset@{off:x},0").write_bytes(
                    data[off:off + ln] if off + ln <= len(data) else cell_bytes)
        dt_to_dir(blob, root / "proc/device-tree")
        (root / "proc/cmdline").write_text(cmdline + "\n")
        if installed_os:
            (root / U.INSTALLED_OS_REL).write_bytes(struct.pack(">I", 0b1110))
        blk = root / "sys/class/block"
        for i, part in enumerate(("esp", "linux", "data") if not post_install else
                                 ("linux_rootfs", "linux_data", "macos_esp"), start=16):
            (blk / f"sda{i}").mkdir(parents=True)
            (blk / f"sda{i}/uevent").write_text(f"MAJOR=8\nMINOR={i}\nDEVNAME=sda{i}\nDEVTYPE=partition\n"
                                                f"PARTN={i}\nPARTNAME={part}\n")
        probe = {
            "root": {"dev": "/dev/sda17", "partlabel": "linux", "type": "ext4", "uuid": ROOT_UUID, "label": "ubuntu",
                     "features": ["has_journal", "ext_attr", "resize_inode", "dir_index", "filetype", "needs_recovery",
                                  "extent", "64bit", "flex_bg", "sparse_super", "large_file", "huge_file", "dir_nlink",
                                  "extra_isize", "metadata_csum"],
                     "block_size": 4096, "blocks_per_group": 32768, "inode_size": 256, "state": "clean"},
            "part_data": {"dev": "/dev/sda18", "partlabel": "data", "type": "ext4", "uuid": HOME_UUID, "label": None,
                          "features": ["has_journal", "extent", "64bit", "flex_bg", "metadata_csum", "filetype"],
                          "block_size": 4096, "inode_size": 256},
            "home_mount": {"dev": "/dev/sda18"},
            "part_esp": {"dev": "/dev/sda16", "uuid": "1A2B-3C4D", "type": "vfat"},
            "boot_separate": False, "cmdline": "root=PARTLABEL=linux rootwait rw", "uname": KVER,
        }
        (cls.base / f"{name}.probe.json").write_text(json.dumps(probe))
        return root

    @classmethod
    def env(cls, name, **extra):
        e = dict(os.environ, ERHAI_MIGRATE_PROBE=str(cls.base / f"{name}.probe.json"),
                 BOOT_SWITCH_BIN=str(cls.boot_switch_bin), ERHAI_SWITCH_ACTIVATE="0")
        e.pop("ROOT", None)
        e.update(extra)
        return e


def run_tool(root, mode, env, *args):
    p = subprocess.run([sys.executable, str(TOOL), mode, "--root", str(root), *args], env=env,
                       capture_output=True, text=True)
    return p.returncode, p.stdout + p.stderr


def run_uefi(root, env, *args):
    p = subprocess.run([sys.executable, str(UEFI), *args, "--root", str(root)], env=env,
                       capture_output=True, text=True)
    return p.returncode, p.stdout + p.stderr


def new_kernel(root, kver, tweak=b"\x01", dtb=None, wdt=None):
    """Install a fake kernel <kver>: the reference Image with one changed byte near the end
    (and CONFIG_GUNYAH_WATCHDOG=<wdt> in its IKCONFIG if given)."""
    img = bytearray(gzip.decompress((root / f"boot/vmlinuz-{KVER}").read_bytes()))
    if wdt:
        img = bytearray(set_ikconfig(bytes(img), wdt))
    img[-16] ^= tweak[0]
    (root / f"boot/vmlinuz-{kver}").write_bytes(gzip.compress(bytes(img), compresslevel=1))
    (root / f"boot/dtb-{kver}").write_bytes(dtb or (root / f"boot/dtb-{KVER}").read_bytes())
    (root / f"usr/lib/modules/{kver}").mkdir(parents=True, exist_ok=True)
    return bytes(img)


def run_hook(root, which, env, *args, deb_params=None):
    e = dict(env, ERHAI_MIGRATE_ROOT=str(root))
    if deb_params:
        e["DEB_MAINT_PARAMS"] = deb_params
    p = subprocess.run(["sh", str(root / f"etc/kernel/{which}.d/zz-erhai-uefi"), *args], env=e,
                       capture_output=True, text=True)
    return p.returncode, p.stdout + p.stderr


class KitTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        Fixture.setup()

    def tearDown(self):
        if not keep():
            for root in Fixture.made:
                shutil.rmtree(root, ignore_errors=True)
        Fixture.made.clear()

    def apply_ok(self, root, name, *args):
        rc, out = run_tool(root, "apply", Fixture.env(name), *args)
        self.assertEqual(rc, 0, out)
        return out

    # -- check ------------------------------------------------------------------------------------
    def test_check_is_read_only_and_ready(self):
        root = Fixture.make("check")
        before = tree(root, exclude=())
        rc, out = run_tool(root, "check", Fixture.env("check"))
        self.assertEqual(rc, 0, out)
        self.assertEqual(tree(root, exclude=()), before, "check modified the tree")
        for s in ("RESULT: READY to apply", "rtc-offset cell moved", "/etc/fstab (after apply)",
                  f"+UUID={ROOT_UUID} / ext4 errors=remount-ro,x-systemd.growfs 0 1",
                  "PLAN create             /etc/kernel/postinst.d/zz-erhai-uefi",
                  "PLAN publish            /boot/erhai.a/", "cmdline arguments match the newest",
                  "no active esp (/boot/efi) mount",
                  "per-cell sysfs read works: rtc-offset@50,0 = 40c33369 (matches the device file)",
                  # the real sysfs window ends at 0x7f: 0xbc is a pre-wipe item, not an apply blocker
                  "target 0xbc..0xbf is not verified: short read at 0xbc: got 0 of 4 bytes",
                  # themojoman's 7.3.6 Image: # CONFIG_GUNYAH_WATCHDOG is not set
                  "has CONFIG_GUNYAH_WATCHDOG=n", "WIPE:   NOT READY for the final backup and the wipe (2 open"):
            self.assertIn(s, out)
        # write order: the guard tool and drop-ins before the unit they guard, .wants links last
        plan = [ln.split()[-1] if "->" not in ln else ln.split()[-3] for ln in out.splitlines()
                if ln.startswith("PLAN ") and "/boot/erhai" not in ln]
        idx = {rel: i for i, rel in enumerate(plan)}
        unit = "/etc/systemd/system/erhai-boot-healthy.service"
        for guard in ("/usr/lib/erhai-migrate/erhai-uefi", unit + ".d/10-erhai-migrate.conf",
                      "/etc/systemd/system/erhai-rtc-sync.service.d/10-erhai-migrate.conf"):
            self.assertLess(idx[guard], idx[unit], guard)
        wants = [i for rel, i in idx.items() if ".wants/" in rel]
        self.assertTrue(wants and min(wants) > max(i for rel, i in idx.items() if ".wants/" not in rel), plan)

    def test_check_full_window_reads_zero(self):
        root = Fixture.make("checkfull", nvmem=nvmem_bytes(size=FULL_NVMEM))
        rc, out = run_tool(root, "check", Fixture.env("checkfull"))
        self.assertEqual(rc, 0, out)
        self.assertIn("target 0xbc..0xbf reads all-zero (unused)", out)
        self.assertIn("(1 open item(s)", out)     # only the watchdog remains

    def test_check_default_mode_and_env_root(self):
        root = Fixture.make("envroot")
        p = subprocess.run([sys.executable, str(TOOL)], env=Fixture.env("envroot", ROOT=str(root)),
                           capture_output=True, text=True)
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn(f"ROOT={root}", p.stdout)

    def test_offline_without_probe_is_blocked(self):
        root = Fixture.make("noprobe")
        env = Fixture.env("noprobe")
        env.pop("ERHAI_MIGRATE_PROBE")
        rc, out = run_tool(root, "check", env)
        self.assertEqual(rc, 2, out)
        self.assertIn("identity unknown", out)

    def test_boot_switch_build_path(self):
        root = Fixture.make("build")
        env = Fixture.env("build")
        env.pop("BOOT_SWITCH_BIN")
        rc, out = run_tool(root, "check", env)
        self.assertEqual(rc, 0, out)
        self.assertIn("boot-switch built from the port snapshot", out)

    # -- apply / idempotency / revert ------------------------------------------------------------
    def test_apply_idempotent_revert(self):
        root = Fixture.make("apply")
        pristine = tree(root)
        out = self.apply_ok(root, "apply")
        self.assertIn("published 7.3.6-sm8750-themojoman to /boot/erhai.a", out)
        # fstab
        fstab = (root / "etc/fstab").read_text()
        self.assertIn(f"UUID={ROOT_UUID} / ext4 errors=remount-ro,x-systemd.growfs 0 1\n", fstab)
        self.assertIn(f"UUID={HOME_UUID} /home ext4", fstab)
        self.assertNotIn("PARTLABEL=linux ", fstab)
        self.assertIn("#PARTLABEL=esp /boot/efi", fstab)
        # published set
        self.assertEqual(os.readlink(root / "boot/erhai"), "erhai.a")
        a = root / "boot/erhai.a"
        self.assertEqual(sorted(p.name for p in a.iterdir()), sorted(U.SLOT_FILES))
        self.assertEqual((a / "vmlinuz").read_bytes(), gzip.decompress((root / f"boot/vmlinuz-{KVER}").read_bytes()))
        self.assertEqual((a / "initrd.img").read_bytes(), U.empty_initramfs())
        self.assertEqual(len(U.empty_initramfs()), 512)
        self.assertEqual((a / "cmdline").read_text(), "root=PARTLABEL=linux_rootfs " + U.THEMOJOMAN_ARGS + "\n")
        info = U.dtb_inspect((a / "dtb").read_bytes())
        self.assertEqual((info["rtc"]["offset"], info["rtc"]["length"]), (0xBC, 4))
        self.assertTrue(info["rtc"]["path"].endswith("/nvram@7100/rtc-offset@bc"))
        # kernel inputs, UKIs and the UKI builder untouched
        for rel in (f"boot/vmlinuz-{KVER}", f"boot/dtb-{KVER}", "boot/7.3.6-b6.efi",
                    "var/lib/dpkg/info/oneplus-erhai-linux-7.3.postinst", "usr/local/sbin/erhai-rtc-sync.py",
                    "etc/systemd/system/erhai-rtc-sync.service", "etc/kernel/postinst.d/dracut"):
            if rel in pristine:
                self.assertEqual(tree(root)[rel], pristine[rel], rel)
        # kit files and boot-switch
        for rel, mode in (("usr/lib/erhai-migrate/erhai-uefi", 0o755), ("etc/kernel/postinst.d/zz-erhai-uefi", 0o755),
                          ("etc/kernel/postrm.d/zz-erhai-uefi", 0o755), ("etc/dpkg/dpkg.cfg.d/erhai-uefi", 0o644),
                          ("usr/bin/boot-switch", 0o755), ("usr/lib/erhai/boot-switch/stage-uefi-linux", 0o755),
                          ("etc/systemd/system/erhai-boot-healthy.service", 0o644),
                          ("etc/systemd/system/erhai-boot-healthy.service.d/10-erhai-migrate.conf", 0o644),
                          ("etc/systemd/system/erhai-rtc-sync.service.d/10-erhai-migrate.conf", 0o644),
                          ("etc/erhai-migrate/uefi.conf", 0o644), ("etc/erhai-migrate/identity.env", 0o644)):
            p = root / rel
            self.assertTrue(p.is_file(), rel)
            self.assertEqual(p.stat().st_mode & 0o7777, mode, rel)
        self.assertEqual(os.readlink(root / "etc/systemd/system/graphical.target.wants/erhai-boot-healthy.service"),
                         "../erhai-boot-healthy.service")
        ident = (root / "etc/erhai-migrate/identity.env").read_text()
        self.assertIn(f"ROOT_FS_UUID={ROOT_UUID}\n", ident)
        self.assertIn(f"HOME_FS_UUID={HOME_UUID}\n", ident)
        self.assertIn('ROOT_FS_LABEL="ubuntu"', ident)
        m = json.loads((root / STATE / "manifest.json").read_text())
        self.assertEqual(m["entries"]["etc/fstab"]["kind"], "modified")
        self.assertEqual((m["sdam_gate"]["status"], m["sdam_gate"]["method"]), ("UNVERIFIED", "nvmem"))
        self.assertFalse(any(e.get("pending") for e in m["entries"].values()))
        backups = list((root / STATE / "backup").iterdir())
        self.assertEqual(len(backups), 1)
        self.assertEqual((backups[0] / "etc/fstab").read_bytes(), (Fixture.pristine / "etc/fstab").read_bytes())
        # status: applied and published, but not ready for the wipe (gate unverified, watchdog)
        rc, out = run_tool(root, "status", Fixture.env("apply"))
        self.assertEqual(rc, 1, out)
        for s in ("READY for the final backup and the wipe: NO", "not verified ZERO (gate UNVERIFIED)",
                  "CONFIG_GUNYAH_WATCHDOG=n: PRE-WIPE BLOCKER", "dtb rtc-offset cell", " OK"):
            self.assertIn(s, out)
        # second apply: no change, no second backup, no A/B flip
        snap = tree(root)
        out = self.apply_ok(root, "apply")
        self.assertIn("nothing to do (already applied)", out)
        self.assertEqual(tree(root), snap)
        self.assertEqual(len(list((root / STATE / "backup").iterdir())), 1)
        self.assertFalse((root / "boot/erhai.b").exists())
        # check after apply: still READY to apply, gate still open
        rc, out = run_tool(root, "check", Fixture.env("apply"))
        self.assertEqual(rc, 0, out)
        self.assertIn("target 0xbc..0xbf is not verified", out)
        # revert: back to the pristine tree (kit state dir kept aside)
        rc, out = run_tool(root, "revert", Fixture.env("apply"))
        self.assertEqual(rc, 0, out)
        self.assertEqual(tree(root), pristine)
        self.assertTrue(any(p.name.startswith("reverted-") for p in (root / STATE).iterdir()))
        rc, out = run_tool(root, "revert", Fixture.env("apply"))
        self.assertEqual(rc, 0, out)
        self.assertIn("nothing was applied", out)

    def test_revert_restores_original_after_user_edit(self):
        root = Fixture.make("useredit")
        original = (root / "etc/fstab").read_bytes()
        self.apply_ok(root, "useredit")
        # a user addition is kept by a re-apply (nothing to rewrite, no new backup)
        with open(root / "etc/fstab", "a") as fp:
            fp.write("tmpfs /mnt/x tmpfs defaults 0 0\n")
        self.apply_ok(root, "useredit")
        self.assertEqual(len(list((root / STATE / "backup").iterdir())), 1)
        self.assertIn("tmpfs /mnt/x", (root / "etc/fstab").read_text())
        # someone puts PARTLABEL=linux back: re-apply rewrites it with a second backup; the original stays
        fstab = root / "etc/fstab"
        fstab.write_text(fstab.read_text().replace(f"UUID={ROOT_UUID} /", "PARTLABEL=linux /"))
        self.apply_ok(root, "useredit")
        self.assertEqual(len(list((root / STATE / "backup").iterdir())), 2)
        with open(fstab, "a") as fp:              # edited after the last apply -> revert says so
            fp.write("# local note\n")
        rc, out = run_tool(root, "revert", Fixture.env("useredit"))
        self.assertEqual(rc, 0, out)
        self.assertIn("note: /etc/fstab changed after apply", out)
        self.assertEqual((root / "etc/fstab").read_bytes(), original)

    # -- kernel upgrades through the hooks --------------------------------------------------------
    def test_kernel_upgrade_flip_and_fallback(self):
        root = Fixture.make("upgrade")
        base = gzip.decompress((root / f"boot/vmlinuz-{KVER}").read_bytes())
        (root / f"boot/vmlinuz-{KVER}").write_bytes(gzip.compress(set_ikconfig(base, b"y"), compresslevel=1))
        self.apply_ok(root, "upgrade")
        env = Fixture.env("upgrade")
        a_before = tree(root / "boot/erhai.a", exclude=())
        img = new_kernel(root, "7.3.7-sm8750-themojoman")
        rc, out = run_hook(root, "postinst", env, "7.3.7-sm8750-themojoman", deb_params="configure 7.3.7")
        self.assertEqual(rc, 0, out)
        self.assertEqual(os.readlink(root / "boot/erhai"), "erhai.b")
        self.assertEqual((root / "boot/erhai.b/vmlinuz").read_bytes(), img)
        self.assertEqual(tree(root / "boot/erhai.a", exclude=()), a_before, "previous set must be kept")
        # same hook again (and the dpkg post-invoke path): no flip
        rc, out = run_hook(root, "postinst", env, "7.3.7-sm8750-themojoman")
        self.assertEqual(os.readlink(root / "boot/erhai"), "erhai.b")
        rc, out = run_uefi(root, env, "publish", "--if-configured", "--quiet-unchanged")
        self.assertEqual((rc, out.strip()), (0, ""))
        # postinst.d ignores non-configure maintainer calls
        rc, _ = run_hook(root, "postinst", env, "x", deb_params="abort-upgrade")
        self.assertEqual(rc, 0)
        # rebuilt kernel with the same release string (+bN): content-based, flips back to erhai.a
        img2 = new_kernel(root, "7.3.7-sm8750-themojoman", tweak=b"\x02")
        rc, out = run_uefi(root, env, "publish", "--if-configured", "--quiet-unchanged", "--hook", "dpkg-post-invoke")
        self.assertEqual(rc, 0, out)
        self.assertEqual(os.readlink(root / "boot/erhai"), "erhai.a")
        self.assertEqual((root / "boot/erhai.a/vmlinuz").read_bytes(), img2)
        # removal of 7.3.7 -> postrm republishes the newest remaining (7.3.6)
        for f in ("vmlinuz", "dtb"):
            (root / f"boot/{f}-7.3.7-sm8750-themojoman").unlink()
        rc, out = run_hook(root, "postrm", env, "7.3.7-sm8750-themojoman", deb_params="remove")
        self.assertEqual(rc, 0, out)
        self.assertEqual(os.readlink(root / "boot/erhai"), "erhai.b")
        self.assertEqual(json.loads((root / STATE / "uefi-state.json").read_text())["kver"], KVER)
        rc, out = run_uefi(root, env, "status")
        self.assertEqual(rc, 0, out)
        self.assertIn("previous set kept in /boot/erhai.a", out)
        # manual rollback: flips to the kept set and holds it against later hook runs
        rc, out = run_uefi(root, env, "rollback")
        self.assertEqual(rc, 0, out)
        self.assertEqual(os.readlink(root / "boot/erhai"), "erhai.a")
        rc, out = run_hook(root, "postinst", env, KVER)
        self.assertIn("held on /boot/erhai.a", out)
        self.assertEqual(os.readlink(root / "boot/erhai"), "erhai.a")
        rc, out = run_uefi(root, env, "status")
        self.assertIn("HOLD", out)
        rc, out = run_uefi(root, env, "publish", "--force")
        self.assertEqual(rc, 0, out)
        self.assertEqual(os.readlink(root / "boot/erhai"), "erhai.b")
        # KVER pin in uefi.conf wins over "newest"
        new_kernel(root, "7.4.0-sm8750-themojoman")
        conf = root / "etc/erhai-migrate/uefi.conf"
        conf.write_text(conf.read_text().replace("\nKVER=\n", f"\nKVER={KVER}\n"))
        rc, out = run_uefi(root, env, "publish", "--quiet-unchanged")
        self.assertEqual(rc, 0, out)
        self.assertEqual(json.loads((root / STATE / "uefi-state.json").read_text())["kver"], KVER)

    def test_bad_dtb_fails_closed(self):
        root = Fixture.make("baddtb")
        self.apply_ok(root, "baddtb")
        env = Fixture.env("baddtb")
        before = tree(root / "boot", exclude=())
        good = (root / f"boot/dtb-{KVER}").read_bytes()
        nocell = good.replace(b"rtc-offset@50\0", b"rtc-xffset@50\0")
        self.assertNotEqual(nocell, good)
        new_kernel(root, "7.3.8-sm8750-themojoman", dtb=nocell)
        before = tree(root / "boot", exclude=())
        rc, out = run_hook(root, "postinst", env, "7.3.8-sm8750-themojoman")
        self.assertEqual(rc, 0, out)           # never fails the package
        self.assertIn("expected exactly one rtc-offset cell, found 0", out)
        self.assertEqual(tree(root / "boot", exclude=()), before)
        self.assertTrue((root / STATE / "PUBLISH-FAILED").is_file())
        rc, out = run_uefi(root, env, "status")
        self.assertEqual(rc, 1)
        self.assertIn("LAST PUBLISH FAILED", out)
        # an unexpected cell position (0x54) is refused too
        fdt = U.Fdt(good)
        node = [n for n in fdt.order if n.name == "rtc-offset@50"][0]
        odd = bytearray(good)
        struct.pack_into(">I", odd, node.props["reg"][0], 0x54)
        (root / "boot/dtb-7.3.8-sm8750-themojoman").write_bytes(bytes(odd))
        rc, out = run_uefi(root, env, "publish")
        self.assertEqual(rc, 1)
        self.assertIn("unexpected cell reg <0x54 0x4>", out)
        # fixed dtb -> publish succeeds and clears the marker
        (root / "boot/dtb-7.3.8-sm8750-themojoman").write_bytes(good)
        rc, out = run_uefi(root, env, "publish")
        self.assertEqual(rc, 0, out)
        self.assertFalse((root / STATE / "PUBLISH-FAILED").exists())

    def test_already_moved_dtb_passes_through(self):
        root = Fixture.make("moved")
        moved, action = U.dtb_move_rtc((root / f"boot/dtb-{KVER}").read_bytes())
        self.assertEqual(action, "moved")
        (root / f"boot/dtb-{KVER}").write_bytes(moved)
        self.apply_ok(root, "moved")
        self.assertEqual((root / "boot/erhai.a/dtb").read_bytes(), moved)
        again, action = U.dtb_move_rtc(moved)
        self.assertEqual((again, action), (moved, "already"))

    def test_dtb_change_is_minimal(self):
        src = (REF / f"boot/dtb-{KVER}").read_bytes()
        moved, _ = U.dtb_move_rtc(src)
        self.assertEqual(len(moved), len(src))
        diffs = [i for i, (a, b) in enumerate(zip(src, moved)) if a != b]
        self.assertEqual(len(diffs), 3)          # reg 0x50->0xbc, node name "50"->"bc"
        dtc, fdtget = DTC_ROOT / "usr/bin/dtc", DTC_ROOT / "usr/bin/fdtget"
        if not dtc.is_file():
            self.skipTest("dtc not available for the DTS diff")
        env = dict(os.environ, LD_LIBRARY_PATH=str(DTC_ROOT / "usr/lib/x86_64-linux-gnu"))
        with tempfile.TemporaryDirectory() as t:
            a, b = Path(t, "a.dtb"), Path(t, "b.dtb")
            a.write_bytes(src)
            b.write_bytes(moved)
            da = subprocess.run([str(dtc), "-I", "dtb", "-O", "dts", str(a)], env=env, capture_output=True, text=True).stdout
            db = subprocess.run([str(dtc), "-I", "dtb", "-O", "dts", str(b)], env=env, capture_output=True, text=True).stdout
            import difflib
            changed = [ln for ln in difflib.unified_diff(da.splitlines(), db.splitlines(), lineterm="", n=0)
                       if ln[:1] in "+-" and not ln.startswith(("+++", "---"))]
            self.assertEqual([ln[0] + ln[1:].strip() for ln in changed],
                             ["-rtc-offset@50 {", "-reg = <0x50 0x04>;", "+rtc-offset@bc {", "+reg = <0xbc 0x04>;"])
            node = "/soc@0/spmi@c400000/pmic@0/nvram@7100/rtc-offset@bc"
            out = subprocess.run([str(fdtget), "-t", "x", str(b), node, "reg", node, "phandle",
                                  "/soc@0/spmi@c400000/pmic@0/rtc@6100", "nvmem-cells"],
                                 env=env, capture_output=True, text=True).stdout.split()
            self.assertEqual(out, ["bc", "4", "ef", "ef"])

    def test_layout_matches_port_publisher(self):
        """Our A/B publish must produce what the port's stage-uefi-linux:publish_boot_files produces."""
        port = runpy.run_path(str(KIT / "port/tools/boot-switch/linux/stage-uefi-linux"))
        payload = {"vmlinuz": b"k", "initrd.img": b"i", "dtb": b"d", "cmdline": b"c\n"}
        with tempfile.TemporaryDirectory() as t:
            os.environ["ERHAI_SWITCH_ACTIVATE"] = "0"
            try:
                for _ in range(3):
                    port["publish_boot_files"](Path(t, "port/boot/erhai"), payload)
                    U.publish_boot_files(Path(t, "kit"), payload, live=False)
            finally:
                os.environ.pop("ERHAI_SWITCH_ACTIVATE")
            self.assertEqual(tree(Path(t, "port"), exclude=()), tree(Path(t, "kit"), exclude=()))
            self.assertEqual(os.readlink(Path(t, "kit/boot/erhai")), "erhai.a")

    # -- SDAM gate ----------------------------------------------------------------------------------
    def test_sdam_nonzero_target_blocks(self):
        root = Fixture.make("nonzero", nvmem=nvmem_bytes(size=FULL_NVMEM, target=b"\x00\x00\x01\x00"))
        before = tree(root, exclude=())
        for mode in ("check", "apply"):
            rc, out = run_tool(root, mode, Fixture.env("nonzero"))
            self.assertEqual(rc, 2, out)
            self.assertIn("reads 00000100: something already uses it", out)
        self.assertEqual(tree(root, exclude=()), before)

    def test_rehearsal_verify_sdam(self):
        """The real tablet: 0xbc is beyond the sysfs file. apply records UNVERIFIED; the rehearsal boot (moved
        DTB, writers masked) reads it through the per-cell file and records the gate; status then depends only
        on the kernel's CONFIG_GUNYAH_WATCHDOG."""
        root = Fixture.make("rehearsal")
        env = Fixture.env("rehearsal")
        img = gzip.decompress((root / f"boot/vmlinuz-{KVER}").read_bytes())
        (root / f"boot/vmlinuz-{KVER}").write_bytes(gzip.compress(set_ikconfig(img, b"y"), compresslevel=1))
        self.apply_ok(root, "rehearsal")
        rc, out = run_tool(root, "verify-sdam", env)          # still the normal boot: cell at 0x50
        self.assertEqual(rc, 1, out)
        self.assertIn("boot the rehearsal UKI", out)
        rc, out = run_tool(root, "status", env)
        self.assertEqual(rc, 1, out)
        self.assertIn("CONFIG_GUNYAH_WATCHDOG=y: OK", out)
        moved = (root / "boot/erhai/dtb").read_bytes()

        def boot_rehearsal(cmdline, cell):
            shutil.rmtree(root / "proc")
            shutil.rmtree(root / "sys/bus/nvmem/devices/spmi_sdam1/cells")
            dt_to_dir(moved, root / "proc/device-tree")
            (root / "proc/cmdline").write_text(cmdline + "\n")
            c = root / "sys/bus/nvmem/devices/spmi_sdam1/cells"
            c.mkdir()
            (c / "rtc-offset@bc,0").write_bytes(cell)
        # rehearsal without the masks: a NONZERO read is inconclusive and nothing is recorded
        boot_rehearsal("root=PARTLABEL=linux rootwait rw", struct.pack("<I", 1_765_000_000))
        rc, out = run_uefi(root, env, "rtc-guard", "--for", "rtc-sync")
        self.assertEqual(rc, 1, out)                           # the store is skipped until the gate is ZERO
        self.assertIn("rehearsal boot", out)
        rc, out = run_tool(root, "verify-sdam", env)
        self.assertEqual(rc, 2, out)
        self.assertIn("INCONCLUSIVE", out)
        self.assertEqual(json.loads((root / STATE / "manifest.json").read_text())["sdam_gate"]["status"], "UNVERIFIED")
        # with the masks: ZERO is recorded
        boot_rehearsal(MASKED_CMDLINE, b"\0\0\0\0")
        rc, out = run_tool(root, "verify-sdam", env)
        self.assertEqual(rc, 0, out)
        self.assertIn("gate ZERO recorded", out)
        gate = json.loads((root / STATE / "manifest.json").read_text())["sdam_gate"]
        self.assertEqual((gate["status"], gate["method"], gate["offset"]), ("ZERO", "cell", 0xBC))
        rc, out = run_uefi(root, env, "rtc-guard", "--for", "rtc-sync")
        self.assertEqual(rc, 0, out)
        rc, out = run_uefi(root, env, "rtc-guard", "--for", "healthy")
        self.assertEqual(rc, 1, out)                           # never before the install
        rc, out = run_tool(root, "status", env)
        self.assertEqual(rc, 0, out)
        self.assertIn("READY for the final backup and the wipe: yes", out)
        # a NONZERO read with every writer masked blocks
        root2 = Fixture.make("rehearsal-nz")
        self.apply_ok(root2, "rehearsal-nz")
        root, moved = root2, (root2 / "boot/erhai/dtb").read_bytes()
        boot_rehearsal(MASKED_CMDLINE, b"\x01\0\0\0")
        rc, out = run_tool(root2, "verify-sdam", Fixture.env("rehearsal-nz"))
        self.assertEqual(rc, 2, out)
        self.assertIn("BLOCK", out)
        rc, out = run_tool(root2, "check", Fixture.env("rehearsal-nz"))
        self.assertEqual(rc, 2, out)
        self.assertIn("recorded NONZERO", out)

    def test_sdam_wrong_header_is_unverified(self):
        root = Fixture.make("hdr", header=0x03)
        rc, out = run_tool(root, "check", Fixture.env("hdr"))
        self.assertEqual(rc, 2, out)
        self.assertIn("header 0x44 = 03, expected 04", out)
        self.assertIn("SDAM2 nvmem device", out)

    def test_gate_not_retested_after_apply(self):
        root = Fixture.make("gate", nvmem=nvmem_bytes(size=FULL_NVMEM))
        self.apply_ok(root, "gate")
        nv = root / "sys/bus/nvmem/devices/spmi_sdam1/nvmem"
        nv.write_bytes(nvmem_bytes(size=FULL_NVMEM, target=struct.pack("<I", 1_765_100_000)))
        rc, out = run_tool(root, "check", Fixture.env("gate"))
        self.assertEqual(rc, 0, out)
        self.assertIn("not re-tested", out)

    def test_preexisting_boot_erhai_blocks(self):
        root = Fixture.make("preexist")
        (root / "boot/erhai").mkdir()
        rc, out = run_tool(root, "check", Fixture.env("preexist"))
        self.assertEqual(rc, 2, out)
        self.assertIn("exists and is not a symlink", out)

    # -- systemd guard ------------------------------------------------------------------------------
    def test_rtc_guard(self):
        env = Fixture.env("guard")
        dtb = (REF / f"boot/dtb-{KVER}").read_bytes()
        moved, _ = U.dtb_move_rtc(dtb)
        broken = dtb                    # the live reg file is removed below
        #  name                      dtb     installed-os post-install gate_zero healthy rtc-sync
        cases = (("today-refind",      dtb,    False, False, False, 1, 0),
                 ("rehearsal",         moved,  False, False, False, 1, 1),
                 ("rehearsal-verified", moved, False, False, True,  1, 0),
                 ("unixnu-linux",      moved,  True,  True,  True,  0, 0),
                 ("efi-uki-moved",     moved,  False, True,  True,  0, 0),
                 ("efi-uki-themojoman", dtb,   False, True,  True,  1, 1),
                 ("unixnu-unpatched",  dtb,    True,  True,  True,  1, 1),
                 ("broken-pre",        broken, False, False, False, 1, 0),
                 ("broken-post",       broken, False, True,  True,  0, 0))
        for name, blob, inst, post, gate_zero, want_healthy, want_sync in cases:
            with self.subTest(name):
                root = Fixture.make("g-" + name, dtb=blob, installed_os=inst, post_install=post)
                if name.startswith("broken"):
                    for reg in (root / "proc/device-tree").rglob("rtc-offset@50/reg"):
                        reg.unlink()
                if gate_zero:
                    (root / STATE).mkdir(parents=True, exist_ok=True)
                    (root / STATE / "manifest.json").write_text(json.dumps({"sdam_gate": {"status": "ZERO"}}))
                rc, out = run_uefi(root, env, "rtc-guard", "--for", "healthy")
                self.assertEqual(rc, want_healthy, f"{name}: {out}")
                rc, out = run_uefi(root, env, "rtc-guard", "--for", "rtc-sync")
                self.assertEqual(rc, want_sync, f"{name}: {out}")
                self.assertNotIn("Traceback", out)
                if want_sync and post:
                    self.assertIn("ERROR", out)
                if not keep():
                    shutil.rmtree(root)
                    Fixture.made.remove(root)

    # -- fstab unit cases ---------------------------------------------------------------------------
    def test_fstab_rewrite_cases(self):
        mig = runpy.run_path(str(TOOL), run_name="erhai_migrate_t")
        rw = mig["rewrite_fstab"]
        text = ("PARTLABEL=linux / ext4 defaults 0 1\nPARTLABEL=data /home ext4 defaults 0 2\n"
                "PARTLABEL=esp /boot/efi vfat umask=0077 0 1\n")
        new, notes, problems = rw(text, "R", "H", "E")
        self.assertEqual(problems, [])
        self.assertEqual(new, "UUID=R / ext4 defaults 0 1\nUUID=H /home ext4 defaults 0 2\n"
                              "# erhai-migrate: the old esp (#16) is deleted by the macOS install: "
                              "PARTLABEL=esp /boot/efi vfat umask=0077 0 1\n")
        self.assertEqual(rw(new, "R", "H", "E")[0], new)
        _, _, problems = rw("UUID=R / ext4 d 0 1\nUUID=X /home ext4 d 0 2\n", "R", "H", None)
        self.assertTrue(any("/home is mounted from UUID=X" in p for p in problems))
        _, _, problems = rw("UUID=R / ext4 d 0 1\nPARTLABEL=userdata /srv ext4 d 0 2\n", "R", "H", None)
        self.assertTrue(any("/srv" in p for p in problems))

    def test_dpkg_parses_cfg(self):
        """dpkg itself must accept the dpkg.cfg.d file (a rejected line would break every apt/dpkg run)."""
        if not shutil.which("dpkg"):
            self.skipTest("dpkg not installed")
        src = (KIT / "payload/etc/dpkg/dpkg.cfg.d/erhai-uefi").read_text()
        with tempfile.TemporaryDirectory() as home:
            Path(home, ".dpkg.cfg").write_text(src)
            p = subprocess.run(["dpkg", "--print-architecture"], env=dict(os.environ, HOME=home),
                               capture_output=True, text=True)
            self.assertEqual(p.returncode, 0, p.stderr)
            Path(home, ".dpkg.cfg").write_text(src + "bogus-option-xyz=1\n")   # negative control: file is read
            p = subprocess.run(["dpkg", "--print-architecture"], env=dict(os.environ, HOME=home),
                               capture_output=True, text=True)
            self.assertNotEqual(p.returncode, 0)
            self.assertIn("bogus-option-xyz", p.stderr)

    def test_boot_switch_build_is_deterministic(self):
        """On the tablet every apply recompiles; identical output keeps a second apply a no-op."""
        with tempfile.TemporaryDirectory() as t:
            outs = []
            for i in (1, 2):
                out = Path(t, f"bs{i}")
                subprocess.run([sys.executable, "-B", str(KIT / "port/tools/boot-switch/build.py"), "--host",
                                str(out), str(KIT / "port/boards/erhai/board.toml")], check=True)
                outs.append(out.read_bytes())
            self.assertEqual(outs[0], outs[1])
        root = Fixture.make("rebuild")
        env = Fixture.env("rebuild")
        env.pop("BOOT_SWITCH_BIN")
        for _ in range(2):
            rc, out = run_tool(root, "apply", env)
            self.assertEqual(rc, 0, out)
        self.assertIn("nothing to do (already applied)", out)
        self.assertEqual(len(list((root / STATE / "backup").iterdir())), 1)

    def test_restore_mkfs_line_and_live_probe(self):
        """The RESTORE.md mkfs line on a small file image; fsinfo() parses real blkid/tune2fs output."""
        if not shutil.which("mkfs.ext4") or not shutil.which("tune2fs"):
            self.skipTest("e2fsprogs not installed")
        mig = runpy.run_path(str(TOOL), run_name="erhai_migrate_t")
        restore = (KIT / "RESTORE.md").read_text()
        self.assertIn('mkfs.ext4 -F -b 4096 -U "$ROOT_FS_UUID" ${ROOT_FS_LABEL:+-L "$ROOT_FS_LABEL"} \\\n'
                      '  -O ^inline_data,^encrypt,^casefold,^ea_inode,^meta_bg', restore)
        with tempfile.TemporaryDirectory() as t:
            img = Path(t, "root.img")
            subprocess.run(["truncate", "-s", "256M", str(img)], check=True)
            subprocess.run(["sh", "-c", 'ROOT_FS_UUID=' + ROOT_UUID + ' ROOT_FS_LABEL=ubuntu; '
                            'mkfs.ext4 -q -F -b 4096 -U "$ROOT_FS_UUID" ${ROOT_FS_LABEL:+-L "$ROOT_FS_LABEL"} '
                            '-O ^inline_data,^encrypt,^casefold,^ea_inode,^meta_bg "$1"', "sh", str(img)], check=True)
            info = mig["fsinfo"](str(img))
            self.assertEqual((info.get("uuid"), info.get("label")), (ROOT_UUID, "ubuntu"), info)
            self.assertIn("extent", info["features"])
            incompat = set(info["features"]) & mig["EXT4_INCOMPAT_NAMES"]
            self.assertTrue(incompat <= mig["EXT4DXE_INCOMPAT_OK"], incompat)
            self.assertEqual((info["block_size"], info["blocks_per_group"]), (4096, 32768))

    def test_partial_apply_is_revertable(self):
        root = Fixture.make("partial")
        pristine = tree(root)
        # make one target a directory so apply fails half way through
        (root / "etc/dpkg/dpkg.cfg.d/erhai-uefi").mkdir(parents=True)
        rc, out = run_tool(root, "check", Fixture.env("partial"))
        self.assertEqual(rc, 2, out)              # check sees the conflict ...
        self.assertIn("is a directory", out)
        (root / "etc/dpkg/dpkg.cfg.d/erhai-uefi").rmdir()
        (root / "etc/dpkg/dpkg.cfg.d").rmdir()
        (root / "etc/dpkg").rmdir()
        # ... and a failure inside apply (unwritable directory) leaves a manifest that revert can use
        target = root / "etc/kernel/postrm.d"
        os.chmod(target, 0o555)
        try:
            rc, out = run_tool(root, "apply", Fixture.env("partial"))
        finally:
            os.chmod(target, 0o755)
        if os.geteuid() == 0:
            self.skipTest("root ignores directory permissions")
        self.assertEqual(rc, 1, out)
        self.assertIn("revert` undoes it", out)
        m = json.loads((root / STATE / "manifest.json").read_text())
        self.assertIn("etc/fstab", m["entries"])
        rc, out = run_tool(root, "revert", Fixture.env("partial"))
        self.assertEqual(rc, 0, out)
        self.assertEqual(tree(root), pristine)

    def test_kill_at_each_item(self):
        """A hard kill (os._exit) before or after any single write leaves a tree that revert -- directly or
        after a completing re-apply -- returns to pristine, and the healthy unit never exists without its guard."""
        root = Fixture.make("kill")
        env = Fixture.env("kill")
        pristine = tree(root)
        out = self.apply_ok(root, "kill")
        n = sum(1 for ln in out.splitlines() if ln.startswith(("  created ", "  modified ")))
        self.assertGreater(n, 15)
        rc, out = run_tool(root, "revert", env)
        self.assertEqual((rc, tree(root)), (0, pristine), out)
        unit = root / "etc/systemd/system/erhai-boot-healthy.service"
        guards = [root / "usr/lib/erhai-migrate/erhai-uefi",
                  root / "etc/systemd/system/erhai-boot-healthy.service.d/10-erhai-migrate.conf",
                  root / "etc/systemd/system/erhai-rtc-sync.service.d/10-erhai-migrate.conf"]
        for i in range(n):
            for phase in ("before", "after"):
                with self.subTest(index=i, phase=phase):
                    rc, out = run_tool(root, "apply", dict(env, ERHAI_MIGRATE_TEST_KILL=f"{i}:{phase}"))
                    self.assertEqual(rc, 137, out)
                    if unit.exists():
                        self.assertTrue(all(g.is_file() for g in guards), f"unit without its guard at {i}:{phase}")
                    m = json.loads((root / STATE / "manifest.json").read_text())
                    self.assertTrue(any(e.get("pending") for e in m["entries"].values()))
                    rc, out = run_tool(root, "status", env)
                    self.assertIn("PENDING", out)
                    if (i + (phase == "after")) % 2:
                        self.apply_ok(root, "kill")
                    rc, out = run_tool(root, "revert", env)
                    self.assertEqual(rc, 0, out)
                    self.assertEqual(tree(root), pristine, f"not pristine after a kill at {i}:{phase}")

    def test_preexisting_identical_file_is_left_alone(self):
        """An item identical before the first apply is recorded as preexisting; revert keeps it."""
        root = Fixture.make("preid")
        dst = root / "etc/dpkg/dpkg.cfg.d/erhai-uefi"
        dst.parent.mkdir(parents=True)
        shutil.copy2(KIT / "payload/etc/dpkg/dpkg.cfg.d/erhai-uefi", dst)
        dst.chmod(0o644)
        pristine = tree(root)
        self.apply_ok(root, "preid")
        m = json.loads((root / STATE / "manifest.json").read_text())
        self.assertIn("etc/dpkg/dpkg.cfg.d/erhai-uefi", m["preexisting"])
        rc, out = run_tool(root, "revert", Fixture.env("preid"))
        self.assertEqual(rc, 0, out)
        self.assertEqual(tree(root), pristine)

    def test_checkpoint_failure_is_recorded_and_retried(self):
        root = Fixture.make("ckpt")
        self.apply_ok(root, "ckpt")
        new_kernel(root, "7.3.7-sm8750-themojoman")
        real = U.checkpoint_dir

        def failing(path, live):
            raise U.Fail(f"EXT4_IOC_CHECKPOINT failed on {path}: Input/output error")
        U.checkpoint_dir = failing
        try:
            with self.assertRaises(U.CheckpointFailed) as cm:
                U.publish(str(root), hook="test")
        finally:
            U.checkpoint_dir = real
        self.assertIn("published 7.3.7-sm8750-themojoman to /boot/erhai.b (/boot/erhai -> erhai.b), but NOT "
                      "checkpointed", str(cm.exception))
        self.assertEqual(os.readlink(root / "boot/erhai"), "erhai.b")
        st = json.loads((root / STATE / "uefi-state.json").read_text())
        self.assertEqual((st["slot"], st.get("needs_checkpoint")), ("erhai.b", True))
        rc, out = run_uefi(root, Fixture.env("ckpt"), "status")
        self.assertEqual(rc, 1, out)
        self.assertIn("NOT CHECKPOINTED", out)
        # the next run retries the checkpoint even though the content is unchanged
        rc, out = run_uefi(root, Fixture.env("ckpt"), "publish", "--quiet-unchanged")
        self.assertEqual(rc, 0, out)
        self.assertIn("pending ext4 checkpoint is done now", out)
        self.assertNotIn("needs_checkpoint", json.loads((root / STATE / "uefi-state.json").read_text()))

    def test_watchdog_regression_is_refused(self):
        root = Fixture.make("wdt")
        env = Fixture.env("wdt")
        self.apply_ok(root, "wdt")
        new_kernel(root, "7.3.7-sm8750-themojoman", wdt=b"y")
        rc, out = run_uefi(root, env, "publish")
        self.assertEqual(rc, 0, out)
        rc, out = run_uefi(root, env, "kconfig", str(root / "boot/erhai/vmlinuz"))
        self.assertEqual(out.strip(), "CONFIG_GUNYAH_WATCHDOG=y")
        new_kernel(root, "7.3.8-sm8750-themojoman")          # no Gunyah watchdog again
        before = tree(root / "boot", exclude=())
        rc, out = run_hook(root, "postinst", env, "7.3.8-sm8750-themojoman")
        self.assertEqual(rc, 0, out)
        self.assertIn("has CONFIG_GUNYAH_WATCHDOG=n but the published /boot/erhai.b kernel has it", out)
        self.assertEqual(tree(root / "boot", exclude=()), before)
        rc, out = run_uefi(root, env, "publish", "--force")
        self.assertEqual(rc, 0, out)
        self.assertIn("WARNING: 7.3.8-sm8750-themojoman has CONFIG_GUNYAH_WATCHDOG=n", out)

    def test_kept_slot_modules_warning(self):
        root = Fixture.make("mods")
        env = Fixture.env("mods")
        self.apply_ok(root, "mods")
        # a same-kver rebuild (+bN): new vmlinuz and new module files under the same release string
        new_kernel(root, KVER, tweak=b"\x04")
        mod = root / f"usr/lib/modules/{KVER}/modules.dep"
        mod.write_text("kernel/x.ko:\n")
        os.utime(mod, ns=(1, 1))
        rc, out = run_uefi(root, env, "publish", "--quiet-unchanged")
        self.assertEqual(rc, 0, out)
        self.assertEqual(os.readlink(root / "boot/erhai"), "erhai.b")
        rc, out = run_uefi(root, env, "status")
        self.assertIn(f"/boot/erhai.a ({KVER}): /usr/lib/modules/{KVER} was replaced since it was published", out)
        rc, out = run_uefi(root, env, "rollback")
        self.assertEqual(rc, 0, out)
        self.assertIn("WARNING: /boot/erhai.a", out)

    def test_status_after_install_flags_wrong_dtbs(self):
        """After the install, a boot whose live cell is in the mailbox (themojoman's DTB, e.g. a type=efi UKI)
        is an ERROR, and every /boot/*.efi that embeds such a DTB is named."""
        root = Fixture.make("postefi", post_install=True)
        self.apply_ok(root, "postefi")
        rc, out = run_uefi(root, Fixture.env("postefi"), "status")
        self.assertEqual(rc, 1, out)
        self.assertIn("ERROR: live RTC offset cell at 0x50 is inside the Stage 0 mailbox after the install", out)
        self.assertIn("WARN: /boot/7.3.6-b6.efi embeds a DTB with the RTC cell at 0x50", out)

    def test_restore_partitions_script_guards(self):
        """tools/restore-partitions.sh checks both partitions before the first mkfs (fake commands only)."""
        script = KIT / "tools/restore-partitions.sh"
        with tempfile.TemporaryDirectory() as t:
            t = Path(t)
            b, bin_, dev, log = t / "backup", t / "bin", t / "dev", t / "calls.log"
            for d in (b, bin_, dev):
                d.mkdir()
            ident = (f"ROOT_FS_UUID={ROOT_UUID}\nROOT_FS_LABEL=\"ubuntu\"\nHOME_FS_UUID={HOME_UUID}\n"
                     'HOME_FS_LABEL=""\n')
            src = t / "src"
            (src / "etc/erhai-migrate").mkdir(parents=True)
            (src / "etc/erhai-migrate/identity.env").write_text(ident)
            (src / "boot/erhai.a").mkdir(parents=True)
            os.symlink("erhai.a", src / "boot/erhai")
            if not shutil.which("zstd"):
                self.skipTest("zstd not installed")
            subprocess.run(f"tar -C {src} -cf - ./etc ./boot | zstd -q -o {b}/rootfs.tar.zst", shell=True, check=True)
            subprocess.run(f"tar -C {src} -cf - ./etc | zstd -q -o {b}/home.tar.zst", shell=True, check=True)
            (b / "identity.env").write_text(ident)
            subprocess.run(f"cd {b} && sha256sum rootfs.tar.zst home.tar.zst identity.env > SHA256SUMS",
                           shell=True, check=True)
            (dev / "linux_rootfs").write_text("")
            (dev / "linux_data").write_text("")

            def fake(name, body):
                f = bin_ / name
                f.write_text(f"#!/bin/sh\necho \"{name} $*\" >> {log}\n{body}\n")
                f.chmod(0o755)
            sizes = {"linux_rootfs": 64424509440, "linux_data": 174726316032}

            def setup(ptype="0FC63DAF-8483-4772-8E79-3D69D8477DE4", root_size=sizes["linux_rootfs"], mounted=""):
                log.write_text("")
                fake("lsblk", 'case "$2" in PARTLABEL) basename "$3";; PARTTYPE) echo ' + ptype + ';; esac')
                fake("blockdev", f'case "$2" in */linux_rootfs) echo {root_size};; *) echo {sizes["linux_data"]};; esac')
                fake("findmnt", f'case "$3" in *{mounted or "none-mounted"}) exit 0;; *) exit 1;; esac')
                fake("mkfs.ext4", "exit 0")

            env = dict(os.environ, PATH=f"{bin_}:{os.environ['PATH']}", ERHAI_RESTORE_DEVDIR=str(dev),
                       ERHAI_RESTORE_FAKE_BLOCK="1")
            for label, kw, msg in (("wrong type", {"ptype": "1B81E7E6-F50D-419B-A739-2AEEF8DA3335"}, "partition type"),
                                   ("wrong size", {"root_size": 64424509439}, "64424509439 bytes, expected"),
                                   ("mounted", {"mounted": "linux_data"}, "is mounted")):
                with self.subTest(label):
                    setup(**kw)
                    p = subprocess.run(["sh", str(script), str(b), "--format"], env=env, capture_output=True, text=True)
                    self.assertNotEqual(p.returncode, 0, p.stdout + p.stderr)
                    self.assertIn(msg, p.stderr)
                    self.assertNotIn("mkfs.ext4", log.read_text())
            setup()
            p = subprocess.run(["sh", str(script), str(b)], env=env, capture_output=True, text=True)
            self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
            self.assertIn("all checks passed; nothing written", p.stdout)
            self.assertNotIn("mkfs.ext4", log.read_text())
            (b / "identity.env").write_text(ident.replace(HOME_UUID, ROOT_UUID))
            p = subprocess.run(["sh", str(script), str(b)], env=env, capture_output=True, text=True)
            self.assertNotEqual(p.returncode, 0)
            self.assertIn("SHA256SUMS does not verify", p.stderr)

    def test_shell_syntax(self):
        for f in (KIT / "payload/etc/kernel/postinst.d/zz-erhai-uefi", KIT / "payload/etc/kernel/postrm.d/zz-erhai-uefi",
                  KIT / "tools/snapshot-port.sh", KIT / "tests/run-tests.sh", KIT / "tools/restore-partitions.sh"):
            subprocess.run(["sh", "-n", str(f)], check=True)
        line = [ln for ln in (KIT / "payload/etc/dpkg/dpkg.cfg.d/erhai-uefi").read_text().splitlines()
                if ln.startswith("post-invoke=")]
        self.assertEqual(len(line), 1)
        subprocess.run(["sh", "-n"], input=line[0][len("post-invoke="):], text=True, check=True)
        sc = shutil.which("shellcheck")
        if sc:
            subprocess.run([sc, "-s", "sh", *(str(KIT / p) for p in (
                "payload/etc/kernel/postinst.d/zz-erhai-uefi", "payload/etc/kernel/postrm.d/zz-erhai-uefi",
                "tools/snapshot-port.sh", "tests/run-tests.sh", "tools/restore-partitions.sh"))], check=True)


if __name__ == "__main__":
    unittest.main(verbosity=2)
