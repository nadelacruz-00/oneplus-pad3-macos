// SPDX-License-Identifier: BSD-2-Clause-Patent
// The audio DSP's firmware files (they are never part of the build). UniXNU-sheng's AdspFirmware.c (UPSTREAM) with piano's layout:
// - "modem:NAME": the device's own split image in /image of its firmware partition, a FAT volume read in place through NativeUfs
//   (read only; nothing is installed and the boot image does not grow). piano keeps the headers in NAME.mdt (no NAME.b00) and segment
//   i in NAME.bNN; a segment without file bytes has no piece (adsp.b27 does not exist). An image the partition keeps joined
//   (soccp.mbn: one ELF with its segments in place) is NAME.mbn, read as it is. erhai: the partition of the active slot
//   (erhai-adsp-slot=a|b, else the Qualcomm GPT active bit of modem_a/modem_b); the other only as described at mountPartition;
// - any other path: a joined .mbn on a mounted volume, read through VFS (sm8750-power-fw=DIR).
// Plain reads on the caller's thread: the DSP thread is the only caller.
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/proc.h>
#include <sys/vnode.h>
#include <sys/uio.h>
#include <sys/fcntl.h>
#include <sys/kauth.h>
#include <IOKit/IOLib.h>
#include <pexpert/pexpert.h>
#include "FatVolume.h"
#include "QcomMdt.h"
#include "Sm8750Adsp.h"

// NativeUfs (package/NativeUfs): GPT lookup by name and 4096-byte block reads of any LUN, read only.
extern int native_ufs_part_find(const char *name, uint32_t *lun, uint64_t *first, uint64_t *blocks);
extern int native_ufs_part_read(uint32_t lun, uint64_t lba, uint32_t blocks, void *dst);
// 1 the root start found the macos partition, 0 not decided yet, -1 it never will (NativeUfs.cpp rootDecide).
extern int native_ufs_store_result(const char **why);

// ---- the firmware partition ----
struct partition {
    uint32_t lun;
    uint64_t first;
    uint64_t cached;  // block in block (UINT64_MAX: none)
    uint8_t block[4096];
};
static struct partition *gPart;
static FatVolume *gVolume;

// Bytes of the partition: whole blocks straight into to, the ends of a range through the one-block cache.
static int partitionRead(void *context, uint64_t offset, void *to, size_t length)
{
    struct partition *p = context;
    uint8_t *out = to;
    while (length) {
        const uint64_t lba = offset / 4096;
        const size_t within = (size_t)(offset % 4096);
        if (!within && length >= 4096) {
            const uint32_t n = length / 4096 > 256 ? 256 : (uint32_t)(length / 4096);
            if (!native_ufs_part_read(p->lun, p->first + lba, n, out)) return EIO;
            out += (size_t)n * 4096; offset += (uint64_t)n * 4096; length -= (size_t)n * 4096;
            continue;
        }
        if (p->cached != lba) {
            p->cached = UINT64_MAX;
            if (!native_ufs_part_read(p->lun, p->first + lba, 1, p->block)) return EIO;
            p->cached = lba;
        }
        const size_t take = 4096 - within < length ? 4096 - within : length;
        memcpy(out, p->block + within, take);
        out += take; offset += take; length -= take;
    }
    return 0;
}

// erhai: which modem partition holds the firmware of the slot that booted. XNU sees no androidboot.slot_suffix (the ABL command line
// stops at stage0, which reads only the boot mode; the XNU command line is the build's boot-args plus the menu's), so the slot comes
// from, in order: the boot-arg erhai-adsp-slot=a|b (a manual override; the build does not set it), else the GPT attributes of
// modem_a and modem_b themselves. Qualcomm's ABL marks every partition of the active slot with bit 50 (active) and of the other with
// bit 50 clear (and type 77036cd4-03d5-42bb-8ed1-37e5a88baa34); bit 55 is unbootable. OPD2415 booted from slot b, 2026-12-07:
// modem_a 0x103b000000000000, modem_b 0x107f000000000000. The slot is known when the override is set, when exactly one partition is
// active, or when one is inactive and the other was not found (yet). Then only that slot's partition is used while it may still
// read (a failed GPT lookup or read is retried, never answered with the other slot's firmware); the other slot's is mounted only
// when the slot's own partition reads fine and holds no usable firmware. Neither or both active: modem_a, then modem_b.
#define GPT_ATTR_ACTIVE     (1ull << 50)
#define GPT_ATTR_UNBOOTABLE (1ull << 55)

static const char *errName(int rc)
{
    switch (rc) {
    case -1: return "not tried";
    case 0: return "ok";
    case ENXIO: return "ENXIO";
    case ENOENT: return "ENOENT";
    case EFTYPE: return "EFTYPE";
    case EIO: return "EIO";
    case ENODEV: return "ENODEV";
    case ENOMEM: return "ENOMEM";
    default: return "?";
    }
}

// The attributes of the GPT entry `name` on `lun` (where native_ufs_part_find found it), read the way NativeUfs reads the table.
static int partitionAttributes(uint32_t lun, const char *name, uint64_t *attributes)
{
    uint8_t *block = IOMallocData(4096);
    if (!block) return 0;
    int found = 0;
    const size_t length = strlen(name);
    if (native_ufs_part_read(lun, 1, 1, block) && !memcmp(block, "EFI PART", 8)) {
        uint64_t entriesLba;
        uint32_t count, size;
        memcpy(&entriesLba, block + 72, 8);
        memcpy(&count, block + 80, 4);
        memcpy(&size, block + 84, 4);
        if (size >= 128 && size <= 4096 && count <= 512) {
            for (uint32_t i = 0; i < count && !found; ++i) {
                const uint64_t at = (uint64_t)i * size;
                if (i == 0 || at % 4096 < size) {
                    if (!native_ufs_part_read(lun, entriesLba + at / 4096, 1, block)) break;
                }
                const uint8_t *entry = block + at % 4096;
                size_t n = 0;
                while (n < length && n < 36 && entry[56 + 2 * n] == (uint8_t)name[n] && entry[57 + 2 * n] == 0) ++n;
                if (n == length && (n == 36 || (entry[56 + 2 * n] == 0 && entry[57 + 2 * n] == 0))) {
                    memcpy(attributes, entry + 48, 8);
                    found = 1;
                }
            }
        }
    }
    IOFreeData(block, 4096);
    return found;
}

// NAME.b00, else NAME.mdt, in image/: the headers openModem reads first.
static int haveHeaders(FatVolume *v, const char *name)
{
    char path[48];
    FatFile file;
    snprintf(path, sizeof path, "image/%s.b00", name);
    int rc = fat_open(v, path, &file);
    if (rc == FatNotFound) {
        snprintf(path, sizeof path, "image/%s.mdt", name);
        rc = fat_open(v, path, &file);
    }
    return rc == FatNotFound ? ENOENT : rc ? EIO : 0;
}

// Returns 0 with gPart/gVolume set, or: ENODEV NativeUfs will never read (native-ufs-root unset or 0, or its bring-up failed and no
// modem partition was found: the caller does not retry); ENXIO a partition was not found (the UFS host is still coming up, or a GPT
// read failed: native_ufs_part_find cannot tell "absent" from "unreadable", so this is retried even once NativeUfs is up); EIO a read
// failed (retried); EFTYPE the partitions are there but none is a FAT volume with image/adsp and image/adsp_dtb (not retried). When
// the slot is known (see above), ENXIO/EIO of the slot's own partition is returned as is and the other partition is not mounted.
// One log line per partition.
static int mountPartition(void)
{
    static const char *const names[] = {"modem_a", "modem_b"};
    if (gVolume) return 0;
    unsigned root = 0;
    if (!PE_parse_boot_argn("native-ufs-root", &root, sizeof root) || !root) {
        IOLog("Sm8750Power: adsp: firmware: NativeUfs is not in root mode (native-ufs-root unset or 0): modem_a/modem_b cannot be read; "
              "not retrying (ENODEV)\n");
        return ENODEV;
    }

    // Sampled before the lookups, so a failure it reports already held while they ran.
    const int ready = native_ufs_store_result(NULL);
    uint32_t lun[2] = {0, 0};
    uint64_t first[2] = {0, 0}, blocks[2] = {0, 0}, attr[2] = {0, 0};
    int found[2], known[2] = {0, 0};
    for (unsigned i = 0; i < 2; ++i) {
        found[i] = native_ufs_part_find(names[i], &lun[i], &first[i], &blocks[i]);
        if (found[i]) known[i] = partitionAttributes(lun[i], names[i], &attr[i]);
    }
    if (!found[0] && !found[1]) {
        if (ready < 0) {
            IOLog("Sm8750Power: adsp: firmware: NativeUfs root bring-up failed (store_result -1) and neither modem_a nor modem_b is "
                  "readable; not retrying (ENODEV)\n");
            return ENODEV;
        }
        if (ready > 0)
            IOLog("Sm8750Power: adsp: firmware: NativeUfs is up but neither modem_a nor modem_b was found (absent, or a GPT read "
                  "failed); retrying (ENXIO)\n");
        return ENXIO;  // the UFS host is not up yet, or a lookup failed: openFirmware tries again
    }

    // The order: the override, else the GPT active bit, else a then b. strict: the first is the booted slot's own partition.
    unsigned order[2] = {0, 1};
    int strict = 0;
    const char *why = "neither or both GPT active: default order";
    char slot[4] = "";
    if (PE_parse_boot_argn("erhai-adsp-slot", slot, sizeof slot) && (slot[0] == 'a' || slot[0] == 'b') && !slot[1]) {
        order[0] = slot[0] == 'b';
        strict = 1;
        why = "erhai-adsp-slot";
    } else {
        // 1 active, 0 inactive, -1 not found. A partition that was found but whose entry did not read: retry rather than guess.
        int state[2];
        for (unsigned i = 0; i < 2; ++i) {
            if (found[i] && !known[i]) {
                IOLog("Sm8750Power: adsp: firmware: %s LUN %u: its GPT entry did not read; retrying (EIO)\n", names[i], lun[i]);
                return EIO;
            }
            state[i] = !found[i] ? -1 : ((attr[i] & GPT_ATTR_ACTIVE) && !(attr[i] & GPT_ATTR_UNBOOTABLE)) ? 1 : 0;
        }
        for (unsigned i = 0; i < 2 && !strict; ++i) {
            if (state[i] == 1 && state[!i] != 1) {
                order[0] = i;
                strict = 1;
                why = "GPT active bit 50";
            } else if (state[i] == 0 && state[!i] == -1) {
                order[0] = !i;
                strict = 1;
                why = i ? "modem_b inactive (GPT bit 50 clear), modem_a not found yet"
                        : "modem_a inactive (GPT bit 50 clear), modem_b not found yet";
            }
        }
    }
    order[1] = !order[0];
    for (unsigned i = 0; i < 2; ++i) {
        if (found[i] && known[i])
            IOLog("Sm8750Power: adsp: firmware: %s LUN %u at %llu, %llu blocks, GPT attributes %#llx (%s)\n", names[i], lun[i],
                  (unsigned long long)first[i], (unsigned long long)blocks[i], (unsigned long long)attr[i],
                  (attr[i] & GPT_ATTR_ACTIVE) ? "active" : "inactive");
        else if (found[i])
            IOLog("Sm8750Power: adsp: firmware: %s LUN %u at %llu, %llu blocks, GPT attributes unreadable\n", names[i], lun[i],
                  (unsigned long long)first[i], (unsigned long long)blocks[i]);
    }
    IOLog("Sm8750Power: adsp: firmware: trying %s%s then %s (%s)\n", names[order[0]], strict ? " (the booted slot's)" : "",
          names[order[1]], why);

    struct partition *p = IOMallocType(struct partition);
    FatVolume *v = IOMallocType(FatVolume);
    int result[2] = {-1, -1};  // -1: not tried
    int chosen = -1, held = 0;
    for (unsigned k = 0; k < 2 && chosen < 0 && !held; ++k) {
        const unsigned i = order[k];
        if (!found[i]) {
            result[i] = ENXIO;  // in no LUN's GPT, or a GPT read failed
        } else {
            p->lun = lun[i];
            p->first = first[i];
            p->cached = UINT64_MAX;
            int rc = fat_mount(v, blocks[i] * 4096, partitionRead, p);
            rc = rc == FatReadError ? EIO : rc ? EFTYPE : 0;
            // Both images from the same partition: accept it only when both headers are there.
            if (!rc) rc = haveHeaders(v, "adsp_dtb");
            if (!rc) rc = haveHeaders(v, "adsp");
            result[i] = rc;
            if (!rc) chosen = (int)i;
        }
        // The booted slot's partition may yet read: retry it rather than load the other slot's firmware.
        if (chosen < 0 && k == 0 && strict) {
            if (result[i] == ENXIO || result[i] == EIO) held = 1;
            else
                IOLog("Sm8750Power: adsp: firmware: %s reads but holds no usable image/adsp* (%s); falling back to %s, which may hold "
                      "another firmware version\n", names[i], errName(result[i]), names[!i]);
        }
    }
    IOLog("Sm8750Power: adsp: firmware: %s %s, %s %s\n", names[0], errName(result[0]), names[1], errName(result[1]));
    if (chosen < 0) {
        IOFreeType(p, struct partition);
        IOFreeType(v, FatVolume);
        if (held) {
            IOLog("Sm8750Power: adsp: firmware: %s (the booted slot's) is not readable yet; retrying (%s)\n", names[order[0]],
                  errName(result[order[0]]));
            return result[order[0]];
        }
        // A failed read or lookup may pass; a partition that is there but holds no firmware will not change.
        if (result[0] == EIO || result[1] == EIO) return EIO;
        if (result[0] == ENXIO || result[1] == ENXIO) return ENXIO;
        return EFTYPE;
    }
    IOLog("Sm8750Power: adsp: firmware partition %s (LUN %u, %llu blocks of 4 KiB)\n", names[chosen], p->lun,
          (unsigned long long)blocks[chosen]);
    gPart = p;
    gVolume = v;
    return 0;
}

struct modem_image {
    QcomMdtSplit split;
    FatFile piece[QCOM_MDT_MAX_SEGMENTS];
    int joined;      // image/NAME.mbn: piece[0] is the whole file
};

static int pieceRead(void *context, unsigned piece, uint64_t offset, void *to, size_t length)
{
    struct modem_image *m = context;
    return fat_read(gVolume, &m->piece[piece], offset, to, length);
}

static int openModem(const char *name, struct modem_image **image, uint64_t *size)
{
    char path[48];
    int rc = mountPartition();
    if (rc) return rc;
    struct modem_image *m = IOMallocType(struct modem_image);
    FatFile headers;
    // the headers: NAME.b00 where the image has one, else the start of NAME.mdt
    snprintf(path, sizeof path, "image/%s.b00", name);
    rc = fat_open(gVolume, path, &headers);
    if (rc == FatNotFound) {
        snprintf(path, sizeof path, "image/%s.mdt", name);
        rc = fat_open(gVolume, path, &headers);
    }
    if (rc == FatNotFound) {   // an image kept joined: NAME.mbn, read as it is
        snprintf(path, sizeof path, "image/%s.mbn", name);
        rc = fat_open(gVolume, path, &headers);
        if (!rc) {
            if (headers.size < 52) {IOFreeType(m, struct modem_image); return EFTYPE;}
            m->joined = 1;
            m->piece[0] = headers;
            *image = m;
            *size = headers.size;
            return 0;
        }
    }
    if (rc == FatNotFound) rc = ENOENT;
    else if (rc) rc = EIO;
    else if (headers.size < 52 || headers.size > 1024 * 1024) rc = EFTYPE;
    const uint32_t bytes = rc ? 0 : (headers.size > 64 * 1024 ? 64 * 1024 : headers.size);  // the headers are at its start
    uint8_t *copy = rc ? NULL : IOMallocData(bytes);
    if (!rc && !copy) rc = ENOMEM;
    if (!rc && fat_read(gVolume, &headers, 0, copy, bytes)) rc = EIO;
    if (!rc && qcom_mdt_split(&m->split, copy, bytes)) rc = EFTYPE;
    if (copy) IOFreeData(copy, bytes);
    for (unsigned i = 0; !rc && i < m->split.count; ++i) {
        if (!m->split.piece[i].size) continue;
        if (i == 0) {m->piece[0] = headers; continue;}
        snprintf(path, sizeof path, "image/%s.b%02u", name, i);
        if (fat_open(gVolume, path, &m->piece[i])) rc = ENOENT;
        else if (m->piece[i].size < m->split.piece[i].size) rc = EFTYPE;
    }
    if (rc) {IOFreeType(m, struct modem_image); return rc;}
    *image = m;
    *size = m->split.size;
    return 0;
}

// ---- both kinds ----
struct sm8750_fw {
    vnode_t vnode;
    struct modem_image *modem;
};

int sm8750_fw_open(const char *path, void **handle, uint64_t *size)
{
    struct sm8750_fw *fw = IOMallocType(struct sm8750_fw);
    int error;
    if (!strncmp(path, "modem:", 6)) {
        error = openModem(path + 6, &fw->modem, size);
    } else {
        vfs_context_t ctx = vfs_context_kernel();
        struct vnode_attr va;
        error = vnode_open(path, FREAD, 0, 0, &fw->vnode, ctx);
        if (!error) {
            VATTR_INIT(&va);
            VATTR_WANTED(&va, va_data_size);
            if ((error = vnode_getattr(fw->vnode, &va, ctx)) || !VATTR_IS_SUPPORTED(&va, va_data_size) || !va.va_data_size) {
                vnode_close(fw->vnode, FREAD, ctx);
                fw->vnode = NULLVP;
                if (!error) error = EFTYPE;
            } else {
                *size = va.va_data_size;
            }
        }
    }
    if (error) {IOFreeType(fw, struct sm8750_fw); return error;}
    *handle = fw;
    return 0;
}

int sm8750_fw_read(void *handle, uint64_t offset, void *to, size_t length)
{
    struct sm8750_fw *fw = handle;
    if (fw->modem && fw->modem->joined) {
        if (offset > fw->modem->piece[0].size || length > fw->modem->piece[0].size - offset) return EIO;
        return fat_read(gVolume, &fw->modem->piece[0], offset, to, length) ? EIO : 0;
    }
    if (fw->modem) return qcom_mdt_split_read(&fw->modem->split, pieceRead, fw->modem, offset, to, length) ? EIO : 0;
    vfs_context_t ctx = vfs_context_kernel();
    uint8_t *out = (uint8_t *)to;
    while (length) {
        const int want = length > (1u << 30) ? (1 << 30) : (int)length;
        int resid = want;
        const int error = vn_rdwr(UIO_READ, fw->vnode, (caddr_t)out, want, (off_t)offset, UIO_SYSSPACE, IO_NOAUTH,
                                  vfs_context_ucred(ctx), &resid, vfs_context_proc(ctx));
        if (error) return error;
        if (resid == want) return EIO;  /* end of file before the bytes asked for */
        out += want - resid;
        offset += (uint64_t)(want - resid);
        length -= (size_t)(want - resid);
    }
    return 0;
}

void sm8750_fw_close(void *handle)
{
    struct sm8750_fw *fw = handle;
    if (!fw) return;
    if (fw->modem) IOFreeType(fw->modem, struct modem_image);
    if (fw->vnode) vnode_close(fw->vnode, FREAD, vfs_context_kernel());
    IOFreeType(fw, struct sm8750_fw);
}
