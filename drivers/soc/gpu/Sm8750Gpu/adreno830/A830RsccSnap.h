/* SPDX-License-Identifier: BSD-2-Clause-Patent AND MIT */
#ifndef A830_RSCC_SNAP_H
#define A830_RSCC_SNAP_H
#include "A830Regs.h"
#include "Sm8750Rpmh.h"
#include <stddef.h>
#include <stdint.h>

/*
 * GPU RSCC snapshot and line formatter (SM8750, SM8750_GPU_WINDOW_RSCC = 0x3d50000+0x10000).
 * Register layout follows Linux drivers/soc/qcom/rpmh-rsc.c (rpmh_rsc_reg_offset_ver_3_0 / ver_2_7)
 * and drivers/gpu/drm/msm/registers/adreno/a6xx_gmu.xml (A8XX_RSCC_TCS0_DRV0_STATUS at 0x34A = byte 0x0D28).
 * Captured only after RSCC sleep completes and strictly before CX GDSC collapses.
 */
enum {
    A830RsccMaxTcs = A8XX_RSCC_TCS_COUNT,
    A830RsccMaxNcpt = 16u,
    A830RsccMaxSlots = A830RsccMaxTcs * A830RsccMaxNcpt,
    /* XNU SERIAL_CONS_BUF_SIZE (256) - 2 = 254; sm8750_a830_note prepends "Sm8750Gpu: " (11 bytes). */
    A830RsccMaxNoteBody = 243u,
};

struct A830RsccTcsState {
    uint32_t control;
    uint32_t status;
    uint32_t cmd_enable;
};

struct A830RsccSlot {
    uint8_t tcs;
    uint8_t cmd;
    uint32_t addr;
    uint32_t data;
    uint32_t msgid;
    uint32_t cmd_status;
};

struct A830RsccSnap {
    bool valid;
    uint32_t rsc_id;
    uint32_t solver_cfg;
    uint32_t prnt_chld_cfg;
    uint32_t rsc_status0;
    uint32_t seq_busy;
    uint32_t irq_enable;
    uint32_t irq_status;
    uint8_t ver_major;
    uint8_t ver_minor;
    uint8_t tcs_count;
    uint8_t ncpt;
    A830RsccTcsState tcs[A830RsccMaxTcs];
    A830RsccSlot slots[A830RsccMaxSlots];
    uint32_t slot_count;
    A830RsccSlot disabled_slots[A830RsccMaxSlots];
    uint32_t disabled_slot_count;
};

static inline void a830CaptureRsccSnap(uint32_t (*rd)(void *ctx, uint32_t offset), void *ctx, A830RsccSnap *out)
{
    if (!out) return;
    *out = A830RsccSnap{};
    if (!rd) return;

    /* Linux rpmh-rsc.c: RSC_DRV_ID (0x00), DRV_SOLVER_CONFIG (0x04), DRV_PRNT_CHLD_CONFIG (0x0C), tcs-offset 0xD00. */
    out->rsc_id = rd(ctx, 0x0000u);
    out->solver_cfg = rd(ctx, 0x0004u);
    out->prnt_chld_cfg = rd(ctx, 0x000Cu);
    out->rsc_status0 = rd(ctx, A830_RSCC_REG_BYTE(A8XX_RSCC_RSC_STATUS0_DRV0));
    out->seq_busy = rd(ctx, A830_RSCC_REG_BYTE(A8XX_RSCC_SEQ_BUSY_DRV0));
    out->irq_enable = rd(ctx, 0x0D00u);
    out->irq_status = rd(ctx, 0x0D04u);

    out->ver_major = uint8_t((out->rsc_id >> 16) & 0xffu);
    out->ver_minor = uint8_t((out->rsc_id >> 8) & 0xffu);

    const bool ver3 = (out->ver_major == 0u || out->ver_major >= 3u);
    const uint32_t reg_control = ver3 ? 0x24u : 0x14u;
    const uint32_t reg_status = ver3 ? 0x28u : 0x18u;
    const uint32_t reg_enable = ver3 ? 0x2Cu : 0x1Cu;
    const uint32_t reg_msgid = ver3 ? 0x34u : 0x30u;
    const uint32_t reg_addr = ver3 ? 0x38u : 0x34u;
    const uint32_t reg_data = ver3 ? 0x3Cu : 0x38u;
    const uint32_t reg_cmd_st = ver3 ? 0x40u : 0x3Cu;
    const uint32_t cmd_stride = ver3 ? 24u : 20u;
    const uint32_t tcs_stride = A830_RSCC_REG_BYTE(A8XX_RSCC_TCS_STRIDE);

    uint32_t cfg_tcs = out->prnt_chld_cfg & 0x3fu;
    if (cfg_tcs == 0u || cfg_tcs > A830RsccMaxTcs) cfg_tcs = A830RsccMaxTcs;
    uint32_t cfg_ncpt = (out->prnt_chld_cfg >> 27) & 0x1fu;
    if (cfg_ncpt == 0u || cfg_ncpt > A830RsccMaxNcpt) cfg_ncpt = A830RsccMaxNcpt;
    while (cfg_ncpt > 0u && (reg_cmd_st + (cfg_ncpt - 1u) * cmd_stride + 4u) > tcs_stride) {
        --cfg_ncpt;
    }

    out->tcs_count = uint8_t(cfg_tcs);
    out->ncpt = uint8_t(cfg_ncpt);
    out->valid = true;

    for (uint32_t t = 0; t < cfg_tcs; ++t) {
        const uint32_t tbase = 0x0D00u + tcs_stride * t;
        const uint32_t ctrl = rd(ctx, tbase + reg_control);
        const uint32_t st = rd(ctx, tbase + reg_status);
        const uint32_t en = rd(ctx, tbase + reg_enable);
        const bool is_amc = (ctrl & 0x10000u) != 0u;
        out->tcs[t] = A830RsccTcsState{ctrl, st, en};
        if (en == 0u && is_amc) continue;
        for (uint32_t c = 0; c < cfg_ncpt; ++c) {
            const uint32_t cbase = tbase + cmd_stride * c;
            if ((en & (1u << c)) != 0u) {
                if (out->slot_count >= A830RsccMaxSlots) continue;
                out->slots[out->slot_count++] = A830RsccSlot{
                    uint8_t(t),
                    uint8_t(c),
                    rd(ctx, cbase + reg_addr),
                    rd(ctx, cbase + reg_data),
                    rd(ctx, cbase + reg_msgid),
                    rd(ctx, cbase + reg_cmd_st),
                };
            } else if (!is_amc && out->disabled_slot_count < A830RsccMaxSlots) {
                const uint32_t addr = rd(ctx, cbase + reg_addr);
                if (addr == 0u) continue;
                out->disabled_slots[out->disabled_slot_count++] = A830RsccSlot{
                    uint8_t(t),
                    uint8_t(c),
                    addr,
                    rd(ctx, cbase + reg_data),
                    rd(ctx, cbase + reg_msgid),
                    rd(ctx, cbase + reg_cmd_st),
                };
            }
        }
    }
}

namespace a830_rscc_fmt {

static inline size_t cstrLen(const char *s)
{
    size_t n = 0u;
    if (!s) return 0u;
    while (s[n] != '\0') ++n;
    return n;
}

static inline size_t appendStr(char *out, size_t cap, size_t pos, const char *s)
{
    if (!cap || !s) return pos < cap ? pos : 0u;
    while (*s != '\0' && pos + 1u < cap) out[pos++] = *s++;
    out[pos] = '\0';
    return pos;
}

static inline size_t appendU32(char *out, size_t cap, size_t pos, uint32_t v)
{
    char tmp[10];
    size_t n = 0u;
    if (v == 0u) return appendStr(out, cap, pos, "0");
    while (v != 0u && n < sizeof(tmp)) {
        tmp[n++] = char('0' + (v % 10u));
        v /= 10u;
    }
    while (n > 0u && pos + 1u < cap) out[pos++] = tmp[--n];
    if (cap) out[pos] = '\0';
    return pos;
}

static inline size_t appendHex(char *out, size_t cap, size_t pos, uint32_t v)
{
    static const char kHex[] = "0123456789abcdef";
    char tmp[8];
    size_t n = 0u;
    if (v == 0u) return appendStr(out, cap, pos, "0x0");
    while (v != 0u && n < 8u) {
        tmp[n++] = kHex[v & 0xfu];
        v >>= 4;
    }
    pos = appendStr(out, cap, pos, "0x");
    while (n > 0u && pos + 1u < cap) out[pos++] = tmp[--n];
    if (cap) out[pos] = '\0';
    return pos;
}

// A resource by its address, a VRM's register as its base's name and the offset; "?" when cmd-db has none.
static inline void resourceName(const uint8_t *db, uint32_t addr, char (&out)[13])
{
    Sm8750CmdDbCursor at = {};
    Sm8750CmdDbEntry e;
    uint32_t offset = 16u;
    (void)appendStr(out, sizeof(out), 0u, "?");
    while (offset && sm8750_cmd_db_next(db, &at, &e) > 0) {
        if (addr - e.addr >= (e.slave == Sm8750CmdDbSlaveVrm ? offset : 1u)) continue;
        offset = addr - e.addr;
        size_t n = 0u;
        while (n < 8u && e.name[n]) out[n] = char(e.name[n]), ++n;
        out[n] = '\0';
        if (offset) (void)appendHex(out, sizeof(out), appendStr(out, sizeof(out), n, "+"), offset);
    }
}

struct LinePacker {
    char line[256];
    size_t cap;
    size_t pos;
    bool has_item;
    uint32_t suspend_n;
    const char *kind;
    uint32_t total;
    uint32_t chunk;
    void (*emit)(void *ctx, const char *line);
    void *ctx;

    void start()
    {
        pos = 0u;
        has_item = false;
        line[0] = '\0';
        pos = appendStr(line, cap, pos, "gpu-rsc suspend ");
        pos = appendU32(line, cap, pos, suspend_n);
        pos = appendStr(line, cap, pos, " ");
        pos = appendStr(line, cap, pos, kind);
        pos = appendStr(line, cap, pos, " (");
        pos = appendU32(line, cap, pos, total);
        pos = appendStr(line, cap, pos, ".");
        pos = appendU32(line, cap, pos, chunk);
        pos = appendStr(line, cap, pos, "): ");
    }

    void add(const char *item)
    {
        const size_t item_len = cstrLen(item);
        const size_t sep_len = has_item ? 2u : 0u;
        if (!item_len || !emit) return;
        if (has_item && pos + sep_len + item_len >= cap) {
            emit(ctx, line);
            ++chunk;
            start();
        }
        if (has_item) pos = appendStr(line, cap, pos, ", ");
        pos = appendStr(line, cap, pos, item);
        has_item = true;
    }

    void finish()
    {
        if (has_item && emit) {
            emit(ctx, line);
            has_item = false;
        }
    }
};

} // namespace a830_rscc_fmt

static inline void a830FormatRsccSnap(const A830RsccSnap *snap, const uint8_t *db, uint32_t suspend_n,
                                      size_t max_body_len, void (*emit)(void *ctx, const char *line), void *ctx)
{
    if (!emit) return;
    size_t cap = max_body_len + 1u;
    if (cap > 256u) cap = 256u;
    if (cap < 32u) return;

    if (!snap || !snap->valid) {
        char line[256];
        size_t p = a830_rscc_fmt::appendStr(line, cap, 0u, "gpu-rsc suspend ");
        p = a830_rscc_fmt::appendU32(line, cap, p, suspend_n);
        (void)a830_rscc_fmt::appendStr(line, cap, p, ": unavailable");
        emit(ctx, line);
        return;
    }

    {
        char line[256];
        size_t p = a830_rscc_fmt::appendStr(line, cap, 0u, "gpu-rsc suspend ");
        p = a830_rscc_fmt::appendU32(line, cap, p, suspend_n);
        p = a830_rscc_fmt::appendStr(line, cap, p, " drv: id=");
        p = a830_rscc_fmt::appendHex(line, cap, p, snap->rsc_id);
        p = a830_rscc_fmt::appendStr(line, cap, p, " ver=");
        p = a830_rscc_fmt::appendU32(line, cap, p, snap->ver_major);
        p = a830_rscc_fmt::appendStr(line, cap, p, ".");
        p = a830_rscc_fmt::appendU32(line, cap, p, snap->ver_minor);
        p = a830_rscc_fmt::appendStr(line, cap, p, " solver=");
        p = a830_rscc_fmt::appendHex(line, cap, p, snap->solver_cfg);
        p = a830_rscc_fmt::appendStr(line, cap, p, " cfg=");
        p = a830_rscc_fmt::appendHex(line, cap, p, snap->prnt_chld_cfg);
        p = a830_rscc_fmt::appendStr(line, cap, p, " (tcs=");
        p = a830_rscc_fmt::appendU32(line, cap, p, snap->tcs_count);
        p = a830_rscc_fmt::appendStr(line, cap, p, " ncpt=");
        p = a830_rscc_fmt::appendU32(line, cap, p, snap->ncpt);
        p = a830_rscc_fmt::appendStr(line, cap, p, ") st0=");
        p = a830_rscc_fmt::appendHex(line, cap, p, snap->rsc_status0);
        p = a830_rscc_fmt::appendStr(line, cap, p, " seq=");
        p = a830_rscc_fmt::appendHex(line, cap, p, snap->seq_busy);
        p = a830_rscc_fmt::appendStr(line, cap, p, " irq=");
        p = a830_rscc_fmt::appendHex(line, cap, p, snap->irq_enable);
        p = a830_rscc_fmt::appendStr(line, cap, p, "/");
        (void)a830_rscc_fmt::appendHex(line, cap, p, snap->irq_status);
        emit(ctx, line);
    }

    {
        a830_rscc_fmt::LinePacker packer{{}, cap, 0u, false, suspend_n, "tcs-state", snap->tcs_count, 0u, emit, ctx};
        packer.start();
        for (uint32_t t = 0; t < snap->tcs_count && t < A830RsccMaxTcs; ++t) {
            char item[64];
            size_t p = a830_rscc_fmt::appendStr(item, sizeof(item), 0u, "tcs");
            p = a830_rscc_fmt::appendU32(item, sizeof(item), p, t);
            p = a830_rscc_fmt::appendStr(item, sizeof(item), p, "(c=");
            p = a830_rscc_fmt::appendHex(item, sizeof(item), p, snap->tcs[t].control);
            p = a830_rscc_fmt::appendStr(item, sizeof(item), p, " s=");
            p = a830_rscc_fmt::appendHex(item, sizeof(item), p, snap->tcs[t].status);
            p = a830_rscc_fmt::appendStr(item, sizeof(item), p, " e=");
            p = a830_rscc_fmt::appendHex(item, sizeof(item), p, snap->tcs[t].cmd_enable);
            (void)a830_rscc_fmt::appendStr(item, sizeof(item), p, ")");
            packer.add(item);
        }
        packer.finish();
    }

    auto emitSlotGroup = [&](const char *kind, const A830RsccSlot *slots, uint32_t count) {
        if (count == 0u) {
            char line[256];
            size_t p = a830_rscc_fmt::appendStr(line, cap, 0u, "gpu-rsc suspend ");
            p = a830_rscc_fmt::appendU32(line, cap, p, suspend_n);
            p = a830_rscc_fmt::appendStr(line, cap, p, " ");
            p = a830_rscc_fmt::appendStr(line, cap, p, kind);
            (void)a830_rscc_fmt::appendStr(line, cap, p, " (0): none");
            emit(ctx, line);
            return;
        }
        a830_rscc_fmt::LinePacker packer{{}, cap, 0u, false, suspend_n, kind, count, 0u, emit, ctx};
        packer.start();
        for (uint32_t i = 0; i < count && i < A830RsccMaxSlots; ++i) {
            const A830RsccSlot &s = slots[i];
            char name[13];
            a830_rscc_fmt::resourceName(db, s.addr, name);
            char item[80];
            size_t p = a830_rscc_fmt::appendStr(item, sizeof(item), 0u, "tcs");
            p = a830_rscc_fmt::appendU32(item, sizeof(item), p, s.tcs);
            p = a830_rscc_fmt::appendStr(item, sizeof(item), p, "[");
            p = a830_rscc_fmt::appendU32(item, sizeof(item), p, s.cmd);
            p = a830_rscc_fmt::appendStr(item, sizeof(item), p, "] ");
            p = a830_rscc_fmt::appendStr(item, sizeof(item), p, name);
            p = a830_rscc_fmt::appendStr(item, sizeof(item), p, "(");
            p = a830_rscc_fmt::appendHex(item, sizeof(item), p, s.addr);
            p = a830_rscc_fmt::appendStr(item, sizeof(item), p, ")=");
            (void)a830_rscc_fmt::appendHex(item, sizeof(item), p, s.data);
            packer.add(item);
        }
        packer.finish();
    };
    emitSlotGroup("slots", snap->slots, snap->slot_count);
    emitSlotGroup("sleep-dis", snap->disabled_slots, snap->disabled_slot_count);
}

#endif
