#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Phase 2b: copy critical <p>_b -> <p>_a inside the OPD2415 RAM installer (revision 2, after review).

OPD2415 LAB TOOLING (OnePlus Pad 3, project 24976), not part of the install path. See docs/OPD2415-PORT.en.md.
The OnePlus ABL refuses `fastboot flash` of the critical partitions (ORDER below) even when critical-unlocked,
so slot A is aligned by copying each verified <p>_b onto <p>_a with dd inside the RAM installer.
WRITES TO THE TABLET: pass 2 only (dd onto the <p>_a partitions in ORDER), and only without --dry-run.
Passes 0, 1 and 3 and --dry-run are read-only. The end of every run sends the RAM installer back to fastboot.
Run it from a checkout of this repository (it imports tools/installer/transport.py).

Usage: ram-copy-a.py --serial SN --expected FILE --fastboot-slot-checked b [--dry-run] [--only NAME ...]
                     [--accept-boot-lun-unverified] [--overwrite-drifted-a NAME ...]
The caller first checks `fastboot getvar current-slot` = b, then boots the RAM installer
(fastboot boot installer.img), then runs this script.

--expected FILE: one line per partition (all 30 of FLASHED + ORDER), '#' lines ignored, 6 columns:
  name img_bytes part_bytes img_sha256 full_sha256_expected full_sha256_current_a
  part_bytes = partition size; full_sha256_expected = sha256 of the whole <p>_b partition (the OTA image
  zero-padded to part_bytes); full_sha256_current_a = sha256 of the whole <p>_a before the copy (your dump).
  Only name, part_bytes and the last two columns are read.

Pass 0 (read-only): session is the RAM installer on tablet SN, nothing mounted, tools present;
        active slot B (cmdline androidboot.slot_suffix if present, plus the operator's fastboot check);
        UFS boot LUN: bBootLunEn must read 2 (slot B's boot LUN) before xbl/xbl_config may be written,
        or the user explicitly accepts it unverified.
Pass 1 (read-only, ALL 30 plan partitions, before any write): each label unique across LUNs; each node on
        its expected disk; sizes; every _b == expected; every fastboot-flashed _a == expected; every target
        _a == recorded old content (or expected -> skip); target not read-only; xbl pair never split.
        Any failure -> no write at all.
Pass 2 (writes, plan order, xbl last): re-resolve and re-hash _b right before each dd; dd conv=fsync;
        flush, drop caches, re-hash _a == expected. Stop at the first failure.
Pass 3 (read-only): sweep of all 30.
Exit: 0 = targets aligned (dry run: all checks pass), 2 = a check failed / not aligned, 3 = SLOT-B DRIFT or
      slot/boot-LUN mismatch, 4 = transport error (an IN-FLIGHT line names a partition that may be partly written).
Never writes any *_b, LUN0 (sda), boot_a, recovery_a or super; never changes the active slot.
"""
import argparse
import re
import shlex
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'installer'))
from transport import Serial  # noqa: E402

ORDER = ['imagefv', 'uefisecapp', 'qupfw', 'keymaster', 'devcfg', 'engineering_cdt', 'aop_config', 'aop',
         'hyp', 'tz', 'uefi', 'abl', 'xbl_ramdump', 'xbl_config', 'xbl']
FLASHED = ['modem', 'dsp', 'bluetooth', 'vbmeta_system', 'vbmeta_vendor', 'pvmfw', 'spuservice', 'soccp_dcd',
           'soccp_debug', 'pdp', 'pdp_cdb', 'shrm', 'cpucp', 'cpucp_dtb', 'featenabler']
ALL30 = FLASHED + ORDER
BOOT_LUN = {'xbl', 'xbl_config'}
# Expected disks (a, b) from drift-check-pre-2b.log and ram-copy-a-dryrun.log.
DISK = {'xbl': ('sdb', 'sdc'), 'xbl_config': ('sdb', 'sdc'), 'engineering_cdt': ('sdd', 'sdd'),
        'vbmeta_system': ('sda', 'sda'), 'vbmeta_vendor': ('sda', 'sda')}
DEFAULT_DISK = ('sde', 'sde')
FORBIDDEN = {'boot', 'recovery', 'super', 'init_boot', 'vendor_boot', 'vbmeta', 'dtbo'}
BOOT_LUN_GLOBS = ['/sys/bus/platform/devices/*ufs*/attributes/boot_lun_enabled',
                  '/sys/devices/platform/*/*ufs*/attributes/boot_lun_enabled',
                  '/sys/devices/platform/*ufs*/attributes/boot_lun_enabled']


class Stop(Exception):
    def __init__(self, msg, code=2):
        super().__init__(msg)
        self.code = code


def load_expected(expected):
    table = {}
    for line in expected.read_text().splitlines():
        if line.strip() and not line.startswith('#'):
            name, _img, part, _ih, full, old_a = line.split()[:6]
            table[name] = dict(part=int(part), full=full, old_a=old_a)
    missing = [p for p in ALL30 if p not in table]
    if missing:
        raise Stop(f'expected.txt lacks {missing}')
    return table


class Tablet:
    def __init__(self, ch):
        self.ch = ch

    def sh(self, cmd, timeout=600):
        return self.ch.run(cmd, timeout=timeout, quiet=True)

    def label_count(self, label):
        out = self.sh('n=0; for u in /sys/class/block/*/uevent; do '
                      f'[ "$(sed -n "s/^PARTNAME=//p" "$u")" = {shlex.quote(label)} ] && n=$((n+1)); done; echo "COUNT $n"')
        m = re.search(r'COUNT (\d+)', out)
        return int(m[1]) if m else -1

    def resolve(self, label):
        out = self.sh(f'n=/dev/disk/by-partlabel/{label}; [ -L "$n" ] && d=$(readlink -f "$n") && [ -b "$d" ] && '
                      f'echo "DEV $d $(blockdev --getsize64 "$d") $(blockdev --getro "$d")" || echo MISSING')
        m = re.search(r'^DEV (/dev/(sd[a-z])\d+) (\d+) (\d)$', out, re.M)
        if not m:
            raise Stop(f'{label}: partition node missing or not a block device ({out.strip()!r})')
        return dict(dev=m[1], disk=m[2], size=int(m[3]), ro=m[4])

    def sha(self, dev):
        out = self.sh(f'sha256sum {dev}')
        m = re.search(r'^([0-9a-f]{64})\s', out, re.M)
        if not m:
            raise Stop(f'sha256sum {dev} failed: {out.strip()!r}')
        return m[1]

    def boot_lun(self):
        out = self.sh(f'for f in {" ".join(BOOT_LUN_GLOBS)}; do [ -r "$f" ] && echo "BLUN $f $(cat "$f")"; done; echo END')
        return re.findall(r'^BLUN (\S+) (\S+)$', out, re.M)


def node(t, p, side, exp):
    label = f'{p}_{side}'
    count = t.label_count(label)
    if count != 1:
        raise Stop(f'{label}: label occurs {count} times across LUNs (must be exactly 1)')
    info = t.resolve(label)
    want = DISK.get(p, DEFAULT_DISK)[0 if side == 'a' else 1]
    if info['disk'] != want:
        raise Stop(f'{label}: on {info["dev"]}, expected disk {want}')
    if info['size'] != exp[p]['part']:
        raise Stop(f'{label}: size {info["size"]} != plan {exp[p]["part"]}')
    return info


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--serial', required=True, help='the tablet serial number (fastboot devices)')
    ap.add_argument('--expected', required=True, type=Path, help='the expected-hash table (see the header)')
    ap.add_argument('--fastboot-slot-checked', required=True, choices=['b'],
                    help='confirms `fastboot getvar current-slot` printed b just before booting the RAM installer')
    ap.add_argument('--dry-run', action='store_true')
    ap.add_argument('--only', nargs='+', choices=ORDER)
    ap.add_argument('--accept-boot-lun-unverified', action='store_true',
                    help='user-approved: allow xbl/xbl_config writes when bBootLunEn cannot be read')
    ap.add_argument('--overwrite-drifted-a', nargs='+', choices=ORDER, default=[],
                    help='only after an interrupted copy: these _a may hold unknown content')
    args = ap.parse_args()
    exp = load_expected(args.expected)
    SERIAL = args.serial
    order = [p for p in ORDER if not args.only or p in args.only]
    assert not (set(order) & FORBIDDEN)
    ch = Serial(None, timeout=90, serial=SERIAL)
    t = Tablet(ch)
    rc, phase, inflight = 2, 'pass0', None
    try:
        # ---- pass 0: session, slot, boot LUN (read-only)
        ident = t.sh('cat /proc/cmdline; echo; echo MOUNTS; cat /proc/mounts; echo; '
                     'for x in dd sha256sum blockdev sync sed readlink cat; do command -v $x >/dev/null || echo "NOTOOL $x"; done')
        words = ident.split()
        if 'erhai.installer=1' not in words or not any(w in words for w in (
                f'oplusboot.serialno={SERIAL}', f'androidboot.serialno={SERIAL}')):
            raise Stop('not the RAM installer on tablet ' + SERIAL)
        if 'NOTOOL' in ident:
            raise Stop('missing tool: ' + ' '.join(re.findall(r'NOTOOL (\S+)', ident)))
        if re.search(r'^/dev/(sd|disk/)', ident.partition('MOUNTS')[2], re.M):
            raise Stop('a storage filesystem is mounted')
        suffix = [w.split('=', 1)[1] for w in words if w.startswith('androidboot.slot_suffix=')]
        if suffix and suffix[-1] != '_b':
            raise Stop(f'cmdline says active slot {suffix[-1]}, not _b', 3)
        print(f'SESSION ok: RAM installer on {SERIAL}; fastboot slot checked: b; cmdline slot_suffix: '
              f'{suffix[-1] if suffix else "absent"}; mode: {"DRY-RUN" if args.dry_run else "WRITE"}', flush=True)
        blun = t.boot_lun()
        lun_vals = {re.sub(r'^0x0*', '', v.lower()) or '0' for _, v in blun}
        print('BOOTLUN', '; '.join(f'{f}={v}' for f, v in blun) or 'unreadable', flush=True)
        if set(order) & BOOT_LUN:
            if blun and lun_vals != {'2'}:
                raise Stop(f'bBootLunEn is {sorted(lun_vals)}, not 2 (slot B boot LUN): refusing xbl/xbl_config', 3)
            if not blun and not args.accept_boot_lun_unverified:
                raise Stop('bBootLunEn unreadable; xbl/xbl_config need --accept-boot-lun-unverified (user OK)')

        # ---- pass 1: every check for all 30 before any write (read-only)
        phase = 'pass1'
        plan, aligned = [], set()
        for p in ALL30:
            a, b = node(t, p, 'a', exp), node(t, p, 'b', exp)
            if a['dev'] == b['dev']:
                raise Stop(f'{p}: _a and _b are the same node {a["dev"]}')
            hb = t.sha(b['dev'])
            if hb != exp[p]['full']:
                raise Stop(f'SLOT-B DRIFT: {p}_b {b["dev"]} = {hb}, expected {exp[p]["full"]}', 3)
            ha = t.sha(a['dev'])
            if ha == exp[p]['full']:
                aligned.add(p)
                print(f'CHECK {p:16} a={a["dev"]:10} b={b["dev"]:10} aligned', flush=True)
                continue
            if p in FLASHED:
                raise Stop(f'{p}_a {a["dev"]} = {ha}: fastboot-flashed partition is not the expected image')
            if ha != exp[p]['old_a'] and p not in args.overwrite_drifted_a:
                raise Stop(f'{p}_a {a["dev"]} = {ha}: neither old content nor expected (drift)')
            if p not in order:
                print(f'CHECK {p:16} a={a["dev"]:10} b={b["dev"]:10} pending (not in this run)', flush=True)
                continue
            if a['ro'] != '0':
                raise Stop(f'{p}_a {a["dev"]} is read-only; not lifting it')
            print(f'CHECK {p:16} a={a["dev"]:10} b={b["dev"]:10} to copy ({exp[p]["part"]} B)', flush=True)
            plan.append((p, a['dev'], b['dev']))
        names = {x[0] for x in plan}
        for one, other in (('xbl_config', 'xbl'), ('xbl', 'xbl_config')):
            if one in names and other not in names and other not in aligned:
                raise Stop(f'{one} without {other} would split the xbl pair; include both')
        print(f'PASS1 ok: {len(plan)} to copy: {" ".join(x[0] for x in plan) or "-"}', flush=True)
        if args.dry_run:
            for p, da, db in plan:
                print(f'DRY dd if={db} of={da} bs=4096 conv=fsync   # {p}', flush=True)
            rc = 0
            return rc

        # ---- pass 2: writes
        phase = 'pass2'
        for i, (p, da, db) in enumerate(plan, 1):
            a, b = node(t, p, 'a', exp), node(t, p, 'b', exp)
            if (a['dev'], b['dev']) != (da, db):
                raise Stop(f'{p}: nodes changed since pass 1')
            if t.sha(db) != exp[p]['full']:
                raise Stop(f'SLOT-B DRIFT: {p}_b changed since pass 1', 3)
            cmd = f'dd if={db} of={da} bs=4096 conv=fsync'
            print(f'[{i}/{len(plan)}] WRITE {p}_a: {cmd}', flush=True)
            inflight = p
            out = t.sh(f'{cmd} 2>&1; echo "DDRC $?"; sync; blockdev --flushbufs {da}; echo 3 >/proc/sys/vm/drop_caches',
                       timeout=900)
            m = re.search(r'DDRC (\d+)', out)
            if not m or m[1] != '0':
                raise Stop(f'{p}_a: dd failed: {out.strip()[-300:]!r}')
            after = t.sha(da)
            if after != exp[p]['full']:
                raise Stop(f'{p}_a {da} after copy = {after}, expected {exp[p]["full"]}')
            inflight = None
            print(f'[{i}/{len(plan)}] PASS {p}_a = {after[:16]}', flush=True)

        # ---- pass 3: sweep (read-only)
        phase = 'pass3'
        bad, bdrift = [], []
        for p in ALL30:
            ha = t.sha(t.resolve(f'{p}_a')['dev'])
            hb = t.sha(t.resolve(f'{p}_b')['dev'])
            if hb != exp[p]['full']:
                bdrift.append(p)
            elif ha != exp[p]['full'] and (p in order or p in FLASHED):
                bad.append(p)
            print(f'SWEEP {p:16} a={"ALIGNED" if ha == exp[p]["full"] else "pending"} '
                  f'b={"ok" if hb == exp[p]["full"] else "DRIFT"}', flush=True)
        if bdrift:
            raise Stop('SLOT-B DRIFT in sweep: ' + ' '.join(bdrift), 3)
        if bad:
            raise Stop('not aligned: ' + ' '.join(bad))
        print('SUMMARY targets aligned; slot B unchanged', flush=True)
        rc = 0
    except Stop as err:
        print(f'STOP ({phase}): {err}', flush=True)
        rc = err.code
    except Exception as err:  # transport errors
        print(f'TRANSPORT ERROR ({phase}): {type(err).__name__}: {err}', flush=True)
        rc = 4
    finally:
        if inflight:
            print(f'IN-FLIGHT {inflight}_a may be partly written; slot A must not be activated. '
                  f'Re-run with --only {inflight} --overwrite-drifted-a {inflight}', flush=True)
        try:
            ch.reboot_bootloader()
        except Exception as err:
            print(f'NOTE reboot-bootloader failed ({err}); the 900 s session timer returns the tablet to fastboot',
                  flush=True)
        try:
            ch.close()
        except Exception:
            pass
    return rc


if __name__ == '__main__':
    sys.exit(main())
