/* SPDX-License-Identifier: MIT */
/* Host models of the SM8750 AOP command DB and of the kernel's RPMh transport for Sm8750Rpmh: the resources of the GPU and the
 * host vote policy of ARCHITECTURE 4.3.3. */
#include "../platform/sm8750/Sm8750Rpmh.h"
#include "Sm8750RpmhVote.h"
#include "tests/CmdDbImage.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x)                                                                    \
    do {                                                                            \
        if (!(x)) {                                                                 \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #x);   \
            abort();                                                                \
        }                                                                           \
    } while (0)

/* ---- command DB image -------------------------------------------------------------------- */

typedef struct {
    int gfx;                                /* 0 drops gfx.lvl */
    int gmxc;                               /* 0 absent, 1 table, 2 all zero, 3 only the first level */
    int gbx;                                /* 0 absent, 1 table */
    uint8_t vcd[3];                         /* SH0, MC0, ACV */
    uint32_t sh0_unit;
    int k90_bcm;                            /* SH0/MC0 aux as REDMI K90 (SM8750) logged it: unit 4800000, width 64/16 */
} Spec;

static const uint16_t CxLevels[16] = {0x0, 0x10, 0x30, 0x38, 0x40, 0x50, 0x60, 0x80, 0x90, 0xc0, 0xe0, 0x100,
    0x120, 0x140, 0x180, 0x1a0};
static const uint16_t MxLevels[16] = {0x0, 0x10, 0x30, 0x40, 0x80, 0xc0, 0x100, 0x140, 0x180, 0x1a0};
static const uint16_t GfxLevels[16] = {0x0, 0x10, 0x30, 0x32, 0x34, 0x38, 0x3c, 0x40, 0x50, 0x80, 0x90, 0xc0,
    0xe0, 0x100};
static const uint16_t GmxcLevels[16] = {0x0, 0x10, 0x30, 0x40, 0x80, 0xc0, 0x100, 0x140, 0x180};
static const uint16_t GbxLevels[16] = {0x0, 0x10, 0x30, 0x40, 0x80};
static const uint16_t OnlyFirst[16] = {0x10};
static const uint16_t Zeros[16] = {0};
static uint8_t db[Sm8750CmdDbBytes];

static void load(const Spec *s)
{
    const CmdDbImageBcm acv = {1, 1, s->vcd[2], 0}, cn0 = {1000, 4, 2, 0};
    const CmdDbImageBcm mc0 = {s->k90_bcm ? 4800000 : 1000000, s->k90_bcm ? 16 : 4, s->vcd[1], 0};
    const CmdDbImageBcm sh0 = {s->k90_bcm ? 4800000 : s->sh0_unit, s->k90_bcm ? 64 : 32, s->vcd[0], 0};
    const CmdDbImageEntry bcm[] = {{"ACV", 0x50000, &acv, 8}, {"MC0", 0x50004, &mc0, 8}, {"SH0", 0x50008, &sh0, 8},
        {"CN0", 0x5000c, &cn0, 8}};
    CmdDbImageEntry arc[5] = {{"cx.lvl", 0x30000, CxLevels, 32}, {"mx.lvl", 0x30010, MxLevels, 32}};
    unsigned n = 2;
    if (s->gfx)
        arc[n++] = (CmdDbImageEntry){"gfx.lvl", 0x30020, GfxLevels, 32};
    if (s->gmxc)
        arc[n++] = (CmdDbImageEntry){"gmxc.lvl", 0x30030, s->gmxc == 1 ? GmxcLevels : s->gmxc == 3 ? OnlyFirst : Zeros, 32};
    if (s->gbx)
        arc[n++] = (CmdDbImageEntry){"gbx.lvl", 0x30080, GbxLevels, 32};
    memset(db, 0, sizeof(db));
    cmd_db_image_slave(db, Sm8750CmdDbSlaveBcm, bcm, 4);
    cmd_db_image_slave(db, Sm8750CmdDbSlaveArc, arc, n);
}

/* An entry of the image: its name, +16 the address, +20 the aux length. */
static uint8_t *entry(const char *name)
{
    Sm8750CmdDbCursor at = {0};
    Sm8750CmdDbEntry e;
    while (sm8750_cmd_db_next(db, &at, &e) > 0)
        if (!strncmp((const char *)e.name, name, 8))
            return db + (e.name - db);
    abort();
}

static const Spec Default = {1, 1, 0, {1, 0, 0}, 1000000, 0};

/* The DT DDR table (qcom,bus-table-ddr, kBps), ARCHITECTURE 4.1.4. */
static const uint32_t DdrKbps[12] = {0, 781250, 2136718, 5285156, 6074218, 6671875, 8171875, 10687500,
    12449218, 14398437, 16500000, 18597656};

/* ---- the kernel's RPMh transport --------------------------------------------------------- */

typedef struct {
    unsigned n;
    uint32_t wait;
    uint32_t addr[16], data[16];
} Sent;

typedef struct {
    int result;                             /* what the transport answers */
    unsigned nsent;
    Sent sent[32];
} Rsc;

static Rsc *platform;

int sm8750_rpmh_write_batch(uint32_t state, const struct sm8750_rpmh_cmd *cmds, unsigned count)
{
    CHECK(state == 0 && platform->nsent < 32);
    Sent *t = &platform->sent[platform->nsent++];
    *t = (Sent){.n = count};
    for (unsigned i = 0; i < count; i++) {
        t->addr[i] = cmds[i].addr;
        t->data[i] = cmds[i].data;
        t->wait |= cmds[i].wait << i;
    }
    return platform->result;
}

/* DRV-2 itself belongs to the transport. */
static uint32_t rsc_read(void *context, uint32_t reg)
{
    (void)context;
    (void)reg;
    abort();
}

static void rsc_write(void *context, uint32_t reg, uint32_t value)
{
    (void)context;
    (void)reg;
    (void)value;
    abort();
}

static void rsc_delay(void *context, unsigned microseconds)
{
    (void)context;
    (void)microseconds;
    abort();
}

static Rsc *rsc_new(void)
{
    Rsc *m = calloc(1, sizeof(*m));
    CHECK(m);
    return m;
}

static Sm8750RpmhIo rsc_io(Rsc *m)
{
    platform = m;
    Sm8750RpmhIo io = {m, rsc_read, rsc_write, rsc_delay};
    return io;
}

/* ---- tests ------------------------------------------------------------------------------- */

static void test_malformed(void)
{
    static const struct {
        const char *name;
        uint32_t failed;
    } short_aux[] = {{"SH0", Sm8750RpmhResSh0}, {"MC0", Sm8750RpmhResMc0}, {"ACV", Sm8750RpmhResAcv}};
    Sm8750RpmhResources res;
    Sm8750CmdDbEntry e;

    /* SH0/MC0/ACV need their aux data, whose unit, width and vcd the votes use; CN0 only its address. */
    load(&Default);
    entry("CN0")[20] = 4;
    CHECK(Sm8750RpmhResourcesParse(db, &res) == Sm8750RpmhOk && res.failed == Sm8750RpmhResNone);
    CHECK(res.cn0.addr == 0x5000c && !res.cn0.unit && !res.cn0.width && !res.cn0.vcd);
    Sm8750RpmhRequest r;
    CHECK(Sm8750RpmhHostCn0Request(&res, &r) == Sm8750RpmhOk);
    CHECK(r.cmd[0].addr == 0x5000c && r.cmd[0].data == 0x60000001);
    for (unsigned i = 0; i < 3; i++) {
        load(&Default);
        entry(short_aux[i].name)[20] = 7;
        CHECK(Sm8750RpmhResourcesParse(db, &res) == Sm8750CmdDbCorrupt && res.failed == short_aux[i].failed);
    }

    /* SH0/MC0 scale by the width and divide by the unit: neither may be 0. */
    for (unsigned field = 0; field < 2; field++) {
        load(&Default);
        CHECK(sm8750_cmd_db_find(db, "MC0", Sm8750CmdDbSlaveBcm, &e) == Sm8750CmdDbOk);
        memset(db + (e.aux - db) + (field ? 4 : 0), 0, field ? 2 : 4);
        CHECK(Sm8750RpmhResourcesParse(db, &res) == Sm8750CmdDbCorrupt && res.failed == Sm8750RpmhResMc0);
        CHECK(res.sh0.addr && res.mc0.addr == 0x50004);     /* what was found is kept for the status page */
    }

    /* Two names, one address: malformed. The later name is reported. */
    static const struct {
        const char *name, *other;
        uint32_t failed;
    } same[] = {{"cx.lvl", "mx.lvl", Sm8750RpmhResCx}, {"gmxc.lvl", "gfx.lvl", Sm8750RpmhResGmxc},
        {"MC0", "SH0", Sm8750RpmhResMc0}, {"CN0", "ACV", Sm8750RpmhResCn0}};
    for (unsigned i = 0; i < 4; i++) {
        load(&Default);
        memcpy(entry(same[i].name) + 16, entry(same[i].other) + 16, 4);
        CHECK(Sm8750RpmhResourcesParse(db, &res) == Sm8750CmdDbCorrupt && res.failed == same[i].failed);
    }
    Spec dummy = Default;                                   /* a dummy gmxc is absent: its address does not count */
    dummy.gmxc = 2;
    dummy.gbx = 1;
    load(&dummy);
    memcpy(entry("gmxc.lvl") + 16, entry("gbx.lvl") + 16, 4);
    CHECK(Sm8750RpmhResourcesParse(db, &res) == Sm8750RpmhOk && !res.gmxc.count && res.gbx.count);

    CHECK(Sm8750RpmhResourcesParse(NULL, &res) == Sm8750CmdDbUnreadable && res.failed == Sm8750RpmhResGfx);
    CHECK(Sm8750RpmhResourcesParse(db, NULL) == Sm8750RpmhArgument);
}

static void test_resources(void)
{
    Sm8750RpmhResources res;
    load(&Default);
    CHECK(Sm8750RpmhResourcesParse(db, &res) == Sm8750RpmhOk && res.failed == Sm8750RpmhResNone);
    CHECK(res.gfx.count == 14 && res.gfx.addr == 0x30020);
    CHECK(res.mx.count == 10 && res.cx.count == 16);
    CHECK(res.gmxc.count == 9 && !res.gbx.count);
    CHECK(res.sh0.addr && res.sh0.unit == 1000000 && res.sh0.width == 32 && res.sh0.vcd == 1);
    CHECK(res.mc0.addr && res.acv.addr && res.cn0.addr == 0x5000c);

    Spec s = Default;
    s.gbx = 1;
    for (s.gmxc = 2; s.gmxc <= 3; s.gmxc++) {               /* all zero, or nothing after the first level: no gMxC (KGSL) */
        load(&s);
        CHECK(Sm8750RpmhResourcesParse(db, &res) == Sm8750RpmhOk && !res.gmxc.count && res.gbx.count == 5);
    }

    s = Default;
    s.gmxc = 0;
    load(&s);
    CHECK(Sm8750RpmhResourcesParse(db, &res) == Sm8750RpmhOk && !res.gmxc.count && !res.gmxc.addr);

    s = Default;
    s.gfx = 0;
    load(&s);
    CHECK(Sm8750RpmhResourcesParse(db, &res) == Sm8750CmdDbNotFound && res.failed == Sm8750RpmhResGfx);

    s = Default;
    s.sh0_unit = 0;
    load(&s);
    CHECK(Sm8750RpmhResourcesParse(db, &res) == Sm8750CmdDbCorrupt && res.failed == Sm8750RpmhResSh0);
    CHECK(res.cx.count && res.mx.count);                    /* what was parsed is kept for the status page */

    static const struct {
        const char *name;
        uint32_t failed;
    } required[] = {{"mx.lvl", Sm8750RpmhResMx}, {"cx.lvl", Sm8750RpmhResCx}, {"SH0", Sm8750RpmhResSh0},
        {"MC0", Sm8750RpmhResMc0}, {"ACV", Sm8750RpmhResAcv}, {"CN0", Sm8750RpmhResCn0}};
    for (unsigned i = 0; i < sizeof(required) / sizeof(required[0]); i++) {
        load(&Default);
        entry(required[i].name)[0] ^= 0x20; /* renamed: the resource is missing */
        CHECK(Sm8750RpmhResourcesParse(db, &res) == Sm8750CmdDbNotFound && res.failed == required[i].failed);
    }
}

static void test_levels(void)
{
    Sm8750RpmhResources res;
    uint32_t h;
    load(&Default);
    CHECK(!Sm8750RpmhResourcesParse(db, &res));
    CHECK(Sm8750RpmhArcTop(&res.cx, &h) == Sm8750RpmhOk && h == 15);
    CHECK(Sm8750RpmhArcTop(&res.mx, &h) == Sm8750RpmhOk && h == 9);

    CHECK(Sm8750RpmhArcTop(&res.gbx, &h) == Sm8750RpmhArgument);              /* absent */
    Sm8750CmdDbArc zero = res.mx;                            /* usable count but no nonzero level: nothing to vote */
    memset(zero.vlvl, 0, sizeof(zero.vlvl));
    CHECK(Sm8750RpmhArcTop(&zero, &h) == Sm8750CmdDbNoLevel);
    zero.count = Sm8750CmdDbMaxLevels + 1;
    CHECK(Sm8750RpmhArcTop(&zero, &h) == Sm8750RpmhArgument && Sm8750RpmhArcTop(NULL, &h) == Sm8750RpmhArgument);
    CHECK(Sm8750RpmhArcTop(&res.cx, NULL) == Sm8750RpmhArgument);

}

static void test_encoding(void)
{
    Sm8750RpmhResources res;
    Sm8750RpmhRequest r;
    CHECK(Sm8750BcmCommand(1, 1, 0, 1) == (uint32_t)Sm8750RpmhCn0On);
    CHECK(Sm8750BcmCommand(1, 0, 0, 0) == (uint32_t)Sm8750RpmhCn0Off);
    CHECK(Sm8750BcmCommand(0, 1, 0x7fff, 0x4001) == (0x20000000u | 0x3fffu << 14 | 1));
    CHECK(Sm8750BcmCommand(5, 7, 2, 3) == (0x60000000u | 2u << 14 | 3));

    load(&Default);                                         /* vcd SH0 1, MC0 0, ACV 0 */
    CHECK(!Sm8750RpmhResourcesParse(db, &res));
    /* GMU bandwidth table rows (Linux a8xx): valid 0 at 0 kBps, ACV BIT(2) from 10687500 kBps. */
    static const struct {
        uint32_t kbps, sh0, mc0, acv;
    } gmu[] = {
        {0, 0x40000000, 0x00000000, 0x40000000},            /* level 0: valid 0 */
        {1, 0x60004001, 0x20004001, 0x60000000},            /* rounds down to 0, clamped to 1 */
        {781250, 0x6186861a, 0x20c3430d, 0x60000000},
        {2136718, 0x642c50b1, 0x22160858, 0x60000000},      /* level 2 */
        {5285156, 0x6a52a94a, 0x252954a5, 0x60000000},      /* level 3 */
        {8171875, 0x6ff5ffd7, 0x27fadfeb, 0x60000000},      /* level 6 */
        {10687500, 0x6fffffff, 0x2a6fe9bf, 0x60000004},     /* level 7: GPU perfmode from here */
        {18597656, 0x6fffffff, 0x2fffffff, 0x60000004},     /* level 11, both clamped */
    };
    /* Host votes (Linux HLOS): SH0/MC0 keepalive (x = y >= 1, never valid 0), ACV BIT(0). */
    static const struct {
        uint32_t kbps, sh0, mc0, acv;
    } host[] = {
        {0, 0x60004001, 0x20004001, 0x40000000},            /* floor 0: keepalive minimum, ACV off */
        {1, 0x60004001, 0x20004001, 0x60000001},
        {2136718, 0x642c50b1, 0x22160858, 0x60000001},      /* pagani-gpu-ddr=2 */
        {5285156, 0x6a52a94a, 0x252954a5, 0x60000001},      /* pagani-gpu-ddr-floor=3 */
        {10687500, 0x6fffffff, 0x2a6fe9bf, 0x60000001},     /* never BIT(2) */
        {18597656, 0x6fffffff, 0x2fffffff, 0x60000001},     /* default: level 11, the author's bandwidth */
    };
    for (unsigned i = 0; i < sizeof(gmu) / sizeof(gmu[0]); i++) {
        CHECK(Sm8750RpmhGmuBwRequest(&res, gmu[i].kbps, &r) == Sm8750RpmhOk);
        CHECK(r.count == 3 && r.wait_mask == 5);
        CHECK(r.cmd[0].addr == 0x50008 && r.cmd[1].addr == 0x50004 && r.cmd[2].addr == 0x50000);
        CHECK(r.cmd[0].data == gmu[i].sh0 && r.cmd[1].data == gmu[i].mc0 && r.cmd[2].data == gmu[i].acv);
    }
    for (unsigned i = 0; i < sizeof(host) / sizeof(host[0]); i++) {
        CHECK(Sm8750RpmhHostDdrRequest(&res, 4 * host[i].kbps, host[i].kbps, &r) == Sm8750RpmhOk);
        CHECK(r.count == 3 && r.wait_mask == 5);
        CHECK(r.cmd[0].addr == 0x50008 && r.cmd[1].addr == 0x50004 && r.cmd[2].addr == 0x50000);
        CHECK(r.cmd[0].data == host[i].sh0 && r.cmd[1].data == host[i].mc0 && r.cmd[2].data == host[i].acv);
    }
    /* Over the whole DT table and around the ACV threshold, the two encodings keep their rules. */
    for (uint32_t i = 0; i < 12 + 4; i++) {
        uint32_t kbps = i < 12 ? DdrKbps[i] : (uint32_t)Sm8750RpmhAcvPerfmodeKbps - 2 + (i - 12);
        Sm8750RpmhRequest g;
        CHECK(!Sm8750RpmhGmuBwRequest(&res, kbps, &g) && !Sm8750RpmhHostDdrRequest(&res, 4 * kbps, kbps, &r));
        for (unsigned b = 0; b < 2; b++) {
            CHECK((r.cmd[b].data & 1u << 29) && ((r.cmd[b].data >> 14) & 0x3fff) && (r.cmd[b].data & 0x3fff));
            CHECK(kbps ? g.cmd[b].data == r.cmd[b].data : !(g.cmd[b].data & 1u << 29));
        }
        CHECK(r.cmd[2].data == (kbps ? 0x60000001u : 0x40000000u));
        CHECK(g.cmd[2].data == (!kbps ? 0x40000000u : kbps >= 10687500 ? 0x60000004u : 0x60000000u));
    }

    /* SH0/MC0 aux as REDMI K90 (SM8750) logged it: unit 4800000, width 64 and 16. No DT level clamps
     * there, so each row checks the arithmetic itself (words computed outside this code). */
    Spec k90 = Default;
    k90.k90_bcm = 1;
    load(&k90);
    CHECK(!Sm8750RpmhResourcesParse(db, &res) && res.sh0.unit == 4800000 && res.mc0.width == 16);
    static const uint32_t k90_rows[12][2] = {
        {0, 0}, {0x60a2c28b, 0x20a2c28b}, {0x61bd06f4, 0x21bd06f4}, {0x644d1134, 0x244d1134},
        {0x64f153c5, 0x24f153c5}, {0x656dd5b7, 0x256dd5b7}, {0x66a65a99, 0x26a65a99}, {0x68b2a2ca, 0x28b2a2ca},
        {0x6a21a886, 0x2a21a886}, {0x6bb7aede, 0x2bb7aede}, {0x6d6db5b6, 0x2d6db5b6}, {0x6f22bc8a, 0x2f22bc8a},
    };
    for (unsigned level = 0; level < 12; level++) {
        Sm8750RpmhRequest g;
        CHECK(!Sm8750RpmhGmuBwRequest(&res, DdrKbps[level], &g) && !Sm8750RpmhHostDdrRequest(&res, 4 * DdrKbps[level], DdrKbps[level], &r));
        if (!level) {
            CHECK(g.cmd[0].data == 0x40000000 && g.cmd[1].data == 0 && g.cmd[2].data == 0x40000000);
            CHECK(r.cmd[0].data == 0x60004001 && r.cmd[1].data == 0x20004001 && r.cmd[2].data == 0x40000000);
            continue;
        }
        CHECK(g.cmd[0].data == k90_rows[level][0] && g.cmd[1].data == k90_rows[level][1]);
        CHECK(r.cmd[0].data == k90_rows[level][0] && r.cmd[1].data == k90_rows[level][1]);
        CHECK(g.cmd[2].data == (level >= 7 ? 0x60000004u : 0x60000000u) && r.cmd[2].data == 0x60000001);
    }

    /* Average and peak apart: this tablet's panel at 120 Hz as Linux votes it, and 547 MHz in each channel. */
    CHECK(!Sm8750RpmhHostDdrRequest(&res, 5193179, 547 * 4000, &r));
    CHECK(r.cmd[0].data == (0x60000000u | 1081u << 14 | 1823) && r.cmd[1].data == (0x20000000u | 1081u << 14 | 1823));
    CHECK(!Sm8750RpmhHostDdrRequest(&res, 0, 547 * 4000, &r) && r.cmd[1].data == (0x20000000u | 1823) && r.cmd[2].data == 0x60000001);
    CHECK(!Sm8750RpmhHostDdrRequest(&res, 1, 0, &r) && r.cmd[1].data == (0x20000000u | 1u << 14) && r.cmd[2].data == 0x60000001);

    Spec s = Default;                                       /* one VCD: only the last BCM commits */
    s.vcd[0] = 0;
    load(&s);
    CHECK(!Sm8750RpmhResourcesParse(db, &res));
    CHECK(!Sm8750RpmhGmuBwRequest(&res, 2136718, &r) && r.wait_mask == 4 && r.cmd[0].data == 0x242c50b1);
    CHECK(!Sm8750RpmhHostDdrRequest(&res, 0, 0, &r) && r.wait_mask == 4 && r.cmd[0].data == 0x20004001);
    s.vcd[1] = 1;                                           /* all different: everything commits */
    s.vcd[2] = 2;
    load(&s);
    CHECK(!Sm8750RpmhResourcesParse(db, &res));
    CHECK(!Sm8750RpmhGmuBwRequest(&res, 2136718, &r) && r.wait_mask == 7 && r.cmd[1].data == 0x62160858);
    CHECK(!Sm8750RpmhHostDdrRequest(&res, 4 * 2136718, 2136718, &r) && r.wait_mask == 7 && r.cmd[1].data == 0x62160858);

    load(&Default);
    CHECK(!Sm8750RpmhResourcesParse(db, &res));
    CHECK(Sm8750RpmhRailRequest(&res, 3, 4, 1, &r) == Sm8750RpmhOk && r.count == 2 && r.wait_mask == 3);
    CHECK(r.cmd[0].addr == 0x30010 && r.cmd[0].data == 3 && r.cmd[1].addr == 0x30000 && r.cmd[1].data == 4);
    CHECK(Sm8750RpmhRailRequest(&res, 3, 4, 0, &r) == Sm8750RpmhOk);
    CHECK(r.cmd[0].addr == 0x30000 && r.cmd[0].data == 4 && r.cmd[1].addr == 0x30010 && r.cmd[1].data == 3);
    CHECK(Sm8750RpmhRailRequest(&res, 10, 4, 1, &r) == Sm8750RpmhArgument);   /* mx has 10 levels */
    CHECK(Sm8750RpmhHostCn0Request(&res, &r) == Sm8750RpmhOk && r.count == 1 && r.wait_mask == 1);
    CHECK(r.cmd[0].addr == 0x5000c && r.cmd[0].data == 0x60000001);
    Sm8750RpmhResources broken = res;
    broken.mc0.unit = 0;
    CHECK(Sm8750RpmhGmuBwRequest(&broken, 2136718, &r) == Sm8750RpmhArgument);
    CHECK(Sm8750RpmhHostDdrRequest(&broken, 4 * 2136718, 2136718, &r) == Sm8750RpmhArgument);
    broken = res;
    broken.cn0.addr = 0;
    CHECK(Sm8750RpmhHostCn0Request(&broken, &r) == Sm8750RpmhArgument);
    broken = res;
    broken.acv.addr = 0;
    CHECK(Sm8750RpmhGmuBwRequest(&broken, 2136718, &r) == Sm8750RpmhArgument);
    broken = res;
    broken.cx.count = 0;
    CHECK(Sm8750RpmhRailRequest(&broken, 3, 4, 1, &r) == Sm8750RpmhArgument);
    CHECK(Sm8750RpmhRailRequest(&res, 3, 16, 1, &r) == Sm8750RpmhArgument);    /* cx has 16 levels: 0..15 */
    CHECK(Sm8750RpmhRailRequest(NULL, 3, 4, 1, &r) == Sm8750RpmhArgument);
    CHECK(Sm8750RpmhRailRequest(&res, 3, 4, 1, NULL) == Sm8750RpmhArgument);
    CHECK(Sm8750RpmhGmuBwRequest(NULL, 0, &r) == Sm8750RpmhArgument);
    CHECK(Sm8750RpmhHostDdrRequest(&res, 0, 0, NULL) == Sm8750RpmhArgument);
    CHECK(Sm8750RpmhHostCn0Request(NULL, &r) == Sm8750RpmhArgument);
    CHECK(Sm8750RpmhHostCn0Request(&res, NULL) == Sm8750RpmhArgument);
}

static void test_write_refusals(void)
{
    Rsc *m = rsc_new();
    Sm8750RpmhIo io = rsc_io(m);
    Sm8750RpmhResult r;
    const Sm8750RpmhCmd good = {0x5000c, 0x60000001}, slave = {0x6000c, 1}, unaligned = {0x5000e, 1};
    CHECK(Sm8750RpmhWriteActive(&io, &good, 1, 1, &r) == Sm8750RpmhOk && m->nsent == 1);
    CHECK(Sm8750RpmhWriteActive(&io, &good, 1, 0, &r) == Sm8750RpmhArgument);
    CHECK(Sm8750RpmhWriteActive(&io, &good, 1, 2, &r) == Sm8750RpmhArgument);
    CHECK(Sm8750RpmhWriteActive(&io, &good, 0, 1, &r) == Sm8750RpmhArgument);
    CHECK(Sm8750RpmhWriteActive(&io, &slave, 1, 1, &r) == Sm8750RpmhArgument);
    CHECK(Sm8750RpmhWriteActive(&io, &unaligned, 1, 1, &r) == Sm8750RpmhArgument && m->nsent == 1);
    static const int answers[][2] = {{49, Sm8750RpmhTimeout}, {6, Sm8750RpmhBusy}, {5, Sm8750RpmhIoError}};
    for (unsigned i = 0; i < 3; i++) {
        m->result = answers[i][0];
        CHECK(Sm8750RpmhWriteActive(&io, &good, 1, 1, &r) == answers[i][1] && r.step == Sm8750RpmhStepProgram);
    }
    free(m);
}

static void check_sent(const Sent *t, unsigned n, uint32_t wait, const uint32_t *addr, const uint32_t *data)
{
    CHECK(t->n == n && t->wait == wait);
    for (unsigned i = 0; i < n; i++)
        CHECK(t->addr[i] == addr[i] && t->data[i] == data[i]);
}

/* HLOS rules on everything the host put on apps DRV-2 (ARCHITECTURE 4.3.2): SH0/MC0 valid with
 * x, y >= 1; CN0 exactly 0x60000001; ACV only BIT(0) or off; ARC levels only. */
static void check_host_rules(const Rsc *m, const Sm8750RpmhResources *res)
{
    for (unsigned s = 0; s < m->nsent; s++) {
        const Sent *t = &m->sent[s];
        for (unsigned i = 0; i < t->n; i++) {
            uint32_t a = t->addr[i], d = t->data[i];
            if (a == res->sh0.addr || a == res->mc0.addr)
                CHECK((d & 1u << 29) && ((d >> 14) & 0x3fff) >= 1 && (d & 0x3fff) >= 1);
            else if (a == res->cn0.addr)
                CHECK(d == 0x60000001);
            else if (a == res->acv.addr)
                CHECK((d & 0x9fffffffu) == 1 || (d & 0x9fffffffu) == 0);
            else if (a == res->gfx.addr || (res->gmxc.count && a == res->gmxc.addr)) {
                uint32_t on = 0;   /* the CX GDSC's other supplies: their enable level or off */
                CHECK(!Sm8750RpmhArcEnableLevel(a == res->gfx.addr ? &res->gfx : &res->gmxc, &on) && (d == on || d == 0));
            } else
                CHECK(a == res->mx.addr || a == res->cx.addr);
        }
    }
}

static void test_host_policy(void)
{
    Sm8750RpmhResources res;
    load(&Default);
    CHECK(!Sm8750RpmhResourcesParse(db, &res));
    Rsc *m = rsc_new();
    Sm8750RpmhIo io = rsc_io(m);
    Sm8750RpmhHost host;
    static const uint32_t rails_up[2] = {0x30010, 0x30000}, rails_down[2] = {0x30000, 0x30010};
    static const uint32_t cn0[1] = {0x5000c}, ddr[3] = {0x50008, 0x50004, 0x50000};

    /* Defaults = the author's measured votes (4.3.3): S1 rails at the table top; S2 CN0 once and
     * DDR level 11 with ACV BIT(0); S5 floor = boot level, so no TCS; nothing is ever revoked. */
    Sm8750RpmhHostInit(&host, &io, &res);
    CHECK(Sm8750RpmhHostRails(&host, 1) == Sm8750RpmhOk && host.held == Sm8750RpmhHeldRails);
    check_sent(&m->sent[0], 2, 3, rails_up, (const uint32_t[]){9, 15});
    CHECK(host.mx_hlvl == 9 && host.cx_hlvl == 15 && host.last.step == Sm8750RpmhStepDone);
    CHECK(Sm8750RpmhHostCn0(&host) == Sm8750RpmhOk);
    check_sent(&m->sent[1], 1, 1, cn0, (const uint32_t[]){0x60000001});
    CHECK(Sm8750RpmhHostDdr(&host, 4 * DdrKbps[Sm8750RpmhDdrDefaultLevel], DdrKbps[Sm8750RpmhDdrDefaultLevel]) == Sm8750RpmhOk);
    check_sent(&m->sent[2], 3, 5, ddr, (const uint32_t[]){0x6fffffff, 0x2fffffff, 0x60000001});
    CHECK(host.held == (Sm8750RpmhHeldRails | Sm8750RpmhHeldCn0 | Sm8750RpmhHeldDdr) && host.ddr_peak == 18597656);
    CHECK(Sm8750RpmhHostDdr(&host, 4 * DdrKbps[Sm8750RpmhDdrDefaultLevel], DdrKbps[Sm8750RpmhDdrDefaultLevel]) == Sm8750RpmhOk);    /* S5 floor */
    CHECK(Sm8750RpmhHostCn0(&host) == Sm8750RpmhOk && Sm8750RpmhHostRails(&host, 1) == Sm8750RpmhOk);
    CHECK(m->nsent == 3 && host.sent == 3);                 /* none of the repeats reached the hardware */
    check_host_rules(m, &res);

    /* M11 single-variable experiments: rails=0 (LOW_SVS), ddr=2, floor 3, floor 0 (keepalive
     * minimum: SH0/MC0 x = y = 1, ACV off, CN0 untouched), then back to the top (raise, mx first). */
    m->nsent = 0;
    Sm8750RpmhHostInit(&host, &io, &res);
    CHECK(Sm8750RpmhHostRails(&host, 0) == Sm8750RpmhOk && host.mx_hlvl == 3 && host.cx_hlvl == 4);
    check_sent(&m->sent[0], 2, 3, rails_up, (const uint32_t[]){3, 4});
    CHECK(Sm8750RpmhHostCn0(&host) == Sm8750RpmhOk);
    CHECK(Sm8750RpmhHostDdr(&host, 4 * DdrKbps[2], DdrKbps[2]) == Sm8750RpmhOk);
    check_sent(&m->sent[2], 3, 5, ddr, (const uint32_t[]){0x642c50b1, 0x22160858, 0x60000001});
    CHECK(Sm8750RpmhHostDdr(&host, 4 * DdrKbps[3], DdrKbps[3]) == Sm8750RpmhOk);
    check_sent(&m->sent[3], 3, 5, ddr, (const uint32_t[]){0x6a52a94a, 0x252954a5, 0x60000001});
    CHECK(Sm8750RpmhHostDdr(&host, 4 * DdrKbps[0], DdrKbps[0]) == Sm8750RpmhOk);
    check_sent(&m->sent[4], 3, 5, ddr, (const uint32_t[]){0x60004001, 0x20004001, 0x40000000});
    CHECK((host.held & Sm8750RpmhHeldDdr) && host.ddr_peak == 0);
    CHECK(Sm8750RpmhHostDdr(&host, 0, 0) == Sm8750RpmhOk && m->nsent == 5);
    CHECK(Sm8750RpmhHostRails(&host, 1) == Sm8750RpmhOk);
    check_sent(&m->sent[5], 2, 3, rails_up, (const uint32_t[]){9, 15});
    CHECK(Sm8750RpmhHostRails(&host, 0) == Sm8750RpmhOk);    /* lowering: cx first */
    check_sent(&m->sent[6], 2, 3, rails_down, (const uint32_t[]){4, 3});
    CHECK(m->nsent == 7 && host.sent == 7);
    check_host_rules(m, &res);

    /* A failed vote leaves the held state as it was, and the next call retries it. */
    m->nsent = 0;
    Sm8750RpmhHostInit(&host, &io, &res);
    CHECK(!Sm8750RpmhHostRails(&host, 1) && !Sm8750RpmhHostDdr(&host, 4 * DdrKbps[11], DdrKbps[11]));
    m->result = 49;
    CHECK(Sm8750RpmhHostCn0(&host) == Sm8750RpmhTimeout);
    CHECK(Sm8750RpmhHostDdr(&host, 4 * DdrKbps[3], DdrKbps[3]) == Sm8750RpmhTimeout);
    CHECK(host.held == (Sm8750RpmhHeldRails | Sm8750RpmhHeldDdr) && host.ddr_peak == 18597656);
    m->result = 0;
    CHECK(Sm8750RpmhHostCn0(&host) == Sm8750RpmhOk && (host.held & Sm8750RpmhHeldCn0));
    CHECK(Sm8750RpmhHostDdr(&host, 4 * DdrKbps[3], DdrKbps[3]) == Sm8750RpmhOk && host.ddr_peak == 5285156);
    CHECK(host.sent == 6 && m->nsent == 6);
    check_host_rules(m, &res);
    free(m);

    /* M11 floor adjustment: every DT level as the floor, down and back up. Each change is one
     * TCS, and no floor ever puts valid 0 on SH0/MC0/CN0 or BIT(2) on ACV. */
    m = rsc_new();
    io = rsc_io(m);
    Sm8750RpmhHostInit(&host, &io, &res);
    CHECK(!Sm8750RpmhHostRails(&host, 1) && !Sm8750RpmhHostCn0(&host) && !Sm8750RpmhHostDdr(&host, 4 * DdrKbps[11], DdrKbps[11]));
    for (int level = 10; level >= 0; level--)
        CHECK(Sm8750RpmhHostDdr(&host, 4 * DdrKbps[level], DdrKbps[level]) == Sm8750RpmhOk && host.ddr_peak == DdrKbps[level]);
    for (int level = 1; level <= 11; level++)
        CHECK(Sm8750RpmhHostDdr(&host, 4 * DdrKbps[level], DdrKbps[level]) == Sm8750RpmhOk);
    CHECK(m->nsent == 3 + 11 + 11 && host.sent == m->nsent);
    check_host_rules(m, &res);
    CHECK(m->sent[13].data[2] == 0x40000000 && m->sent[12].data[2] == 0x60000001);  /* ACV off only at 0 */
    free(m);

    /* No LOW_SVS level in a table: refused before anything is sent. */
    m = rsc_new();
    io = rsc_io(m);
    Sm8750RpmhResources low = res;
    static const uint16_t lowcx[16] = {0x0, 0x10, 0x30, 0x38};
    memcpy(low.cx.vlvl, lowcx, sizeof(lowcx));
    low.cx.count = 4;
    Sm8750RpmhHostInit(&host, &io, &low);
    CHECK(Sm8750RpmhHostRails(&host, 0) == Sm8750CmdDbNoLevel && host.held == 0 && host.sent == 0);
    CHECK(Sm8750RpmhHostRails(&host, 1) == Sm8750RpmhOk);
    check_sent(&m->sent[0], 2, 3, rails_up, (const uint32_t[]){9, 3});
    CHECK(Sm8750RpmhHostRails(NULL, 1) == Sm8750RpmhArgument && Sm8750RpmhHostCn0(NULL) == Sm8750RpmhArgument);
    CHECK(Sm8750RpmhHostDdr(NULL, 0, 0) == Sm8750RpmhArgument);
    Sm8750RpmhHostInit(NULL, &io, &res);                    /* tolerated, does nothing */
    Sm8750RpmhHostInit(&host, &io, NULL);
    CHECK(Sm8750RpmhHostRails(&host, 1) == Sm8750RpmhArgument && Sm8750RpmhHostDdr(&host, 0, 0) == Sm8750RpmhArgument);
    CHECK(Sm8750RpmhHostCn0(&host) == Sm8750RpmhArgument && host.sent == 0);
    free(m);

    /* A cmd-db whose CN0 has no aux still gives the host CN0 vote, to CN0's address. */
    load(&Default);
    entry("CN0")[20] = 0;
    CHECK(!Sm8750RpmhResourcesParse(db, &res) && res.cn0.addr && !res.cn0.unit);
    m = rsc_new();
    io = rsc_io(m);
    Sm8750RpmhHostInit(&host, &io, &res);
    CHECK(Sm8750RpmhHostCn0(&host) == Sm8750RpmhOk);
    check_sent(&m->sent[0], 1, 1, cn0, (const uint32_t[]){0x60000001});
    free(m);
}

/* UniXNU-piano (A830Idle.h, sm8750-gpu-idle=2): the idle rails. From the top (mx 9, cx 15) to NOM (0x100: mx 6, cx 11), cx first, one
 * TCS waiting on both;
 * never above what is held (LOW_SVS stays), nothing at vlvl 0, while the rails are not held or when nothing changes; a failed send
 * keeps the held levels; Sm8750RpmhHostRails puts the top back (mx first). */
static void test_host_idle(void)
{
    Sm8750RpmhResources res;
    load(&Default);
    CHECK(!Sm8750RpmhResourcesParse(db, &res));
    Rsc *m = rsc_new();
    Sm8750RpmhIo io = rsc_io(m);
    Sm8750RpmhHost host;
    static const uint32_t rails_up[2] = {0x30010, 0x30000}, rails_down[2] = {0x30000, 0x30010};
    Sm8750RpmhHostInit(&host, &io, &res);
    CHECK(Sm8750RpmhHostRailsIdle(&host, 0x100, 0x100) == Sm8750RpmhOk && m->nsent == 0 && host.held == 0);
    CHECK(Sm8750RpmhHostRails(&host, 1) == Sm8750RpmhOk && host.mx_hlvl == 9 && host.cx_hlvl == 15);
    CHECK(Sm8750RpmhHostRailsIdle(&host, 0x1c0, 0x1c0) == Sm8750RpmhOk && m->nsent == 1);
    CHECK(Sm8750RpmhHostRailsIdle(&host, 0x100, 0x100) == Sm8750RpmhOk);
    check_sent(&m->sent[1], 2, 3, rails_down, (const uint32_t[]){11, 6});
    CHECK(host.mx_hlvl == 6 && host.cx_hlvl == 11 && host.held == Sm8750RpmhHeldRails);
    CHECK(Sm8750RpmhHostRailsIdle(&host, 0x100, 0x100) == Sm8750RpmhOk && m->nsent == 2);
    CHECK(Sm8750RpmhHostRailsIdle(&host, 0x180, 0x180) == Sm8750RpmhOk && m->nsent == 2);     /* never raised */
    CHECK(Sm8750RpmhHostRailsIdle(&host, 0x1c0, 0x1c0) == Sm8750RpmhOk && m->nsent == 2);     /* no such level: kept */
    CHECK(Sm8750RpmhHostRails(&host, 1) == Sm8750RpmhOk);
    check_sent(&m->sent[2], 2, 3, rails_up, (const uint32_t[]){9, 15});
    CHECK(Sm8750RpmhHostRailsIdle(&host, 0x80, 0x80) == Sm8750RpmhOk);
    check_sent(&m->sent[3], 2, 3, rails_down, (const uint32_t[]){7, 4});
    /* A failed send: the levels held stay, and the next call tries again. */
    CHECK(Sm8750RpmhHostRails(&host, 1) == Sm8750RpmhOk && m->nsent == 5);
    m->result = 49;
    CHECK(Sm8750RpmhHostRailsIdle(&host, 0x100, 0x100) == Sm8750RpmhTimeout && host.mx_hlvl == 9 && host.cx_hlvl == 15);
    m->result = 0;
    CHECK(Sm8750RpmhHostRailsIdle(&host, 0x100, 0x100) == Sm8750RpmhOk && host.mx_hlvl == 6 && host.cx_hlvl == 11);
    check_sent(&m->sent[m->nsent - 1], 2, 3, rails_down, (const uint32_t[]){11, 6});
    /* LOW_SVS held (pagani-gpu-rails=0): NOM is above it, nothing goes up. */
    m->nsent = 0;
    Sm8750RpmhHostInit(&host, &io, &res);
    CHECK(Sm8750RpmhHostRails(&host, 0) == Sm8750RpmhOk && Sm8750RpmhHostRailsIdle(&host, 0x100, 0x100) == Sm8750RpmhOk);
    CHECK(m->nsent == 1 && host.mx_hlvl == 3 && host.cx_hlvl == 4);
    CHECK(Sm8750RpmhHostRailsIdle(NULL, 0x100, 0x100) == Sm8750RpmhArgument);
    check_host_rules(m, &res);
    free(m);
}

/* UniXNU-piano (A830Suspend.h, sm8750-gpu-suspend=1): the suspend's rails. From the top to hlvl 0 (the votes gone) cx first, back to
 * the levels found mx first, one TCS waiting on both; nothing while the rails are not held or unchanged; a
 * level past the table is refused without a TCS; a failed send keeps the levels held; a mixed change goes in the raise order. */
static void test_host_suspend(void)
{
    Sm8750RpmhResources res;
    load(&Default);
    CHECK(!Sm8750RpmhResourcesParse(db, &res));
    Rsc *m = rsc_new();
    Sm8750RpmhIo io = rsc_io(m);
    Sm8750RpmhHost host;
    static const uint32_t rails_up[2] = {0x30010, 0x30000}, rails_down[2] = {0x30000, 0x30010};
    Sm8750RpmhHostInit(&host, &io, &res);
    CHECK(Sm8750RpmhHostRailsSet(&host, 0, 0) == Sm8750RpmhOk && m->nsent == 0 && host.held == 0);   /* not held: nothing */
    CHECK(Sm8750RpmhHostRails(&host, 1) == Sm8750RpmhOk && host.mx_hlvl == 9 && host.cx_hlvl == 15 && m->nsent == 1);
    CHECK(Sm8750RpmhHostRailsSet(&host, 9, 15) == Sm8750RpmhOk && m->nsent == 1);                      /* unchanged */
    CHECK(Sm8750RpmhHostRailsSet(&host, 10, 0) == Sm8750RpmhArgument && Sm8750RpmhHostRailsSet(&host, 0, 16) == Sm8750RpmhArgument);
    CHECK(m->nsent == 1 && host.mx_hlvl == 9 && host.cx_hlvl == 15);
    CHECK(Sm8750RpmhHostRailsSet(&host, 0, 0) == Sm8750RpmhOk);
    check_sent(&m->sent[1], 2, 3, rails_down, (const uint32_t[]){0, 0});
    CHECK(host.mx_hlvl == 0 && host.cx_hlvl == 0 && host.held == Sm8750RpmhHeldRails);
    CHECK(Sm8750RpmhHostRailsSet(&host, 9, 15) == Sm8750RpmhOk);
    check_sent(&m->sent[2], 2, 3, rails_up, (const uint32_t[]){9, 15});
    /* NOM_L1-like levels (mx 6, cx 11) and a mixed change (mx up, cx down): mx first. */
    CHECK(Sm8750RpmhHostRailsSet(&host, 6, 11) == Sm8750RpmhOk);
    check_sent(&m->sent[3], 2, 3, rails_down, (const uint32_t[]){11, 6});
    CHECK(Sm8750RpmhHostRailsSet(&host, 7, 4) == Sm8750RpmhOk);
    check_sent(&m->sent[4], 2, 3, rails_up, (const uint32_t[]){7, 4});
    /* A failed send: the levels held stay, the next call tries again. */
    m->result = 49;
    CHECK(Sm8750RpmhHostRailsSet(&host, 0, 0) == Sm8750RpmhTimeout && host.mx_hlvl == 7 && host.cx_hlvl == 4);
    m->result = 0;
    CHECK(Sm8750RpmhHostRailsSet(&host, 0, 0) == Sm8750RpmhOk && host.mx_hlvl == 0 && host.cx_hlvl == 0);
    check_sent(&m->sent[m->nsent - 1], 2, 3, rails_down, (const uint32_t[]){0, 0});
    CHECK(Sm8750RpmhHostRailsSet(NULL, 0, 0) == Sm8750RpmhArgument);
    check_host_rules(m, &res);
    free(m);
}

/* The CX GDSC's other supplies (Linux's hierarchy: gxclkctl takes GFX and GMXC): gfx and gmxc at the first level that is neither
 * 0 nor RETENTION (rpmhpd enable_corner), one TCS waiting on both, sent only on a change, and back to 0; gfx alone without gmxc. */
static void test_host_gx(void)
{
    Sm8750RpmhResources res;
    load(&Default);
    CHECK(!Sm8750RpmhResourcesParse(db, &res));
    uint32_t h = 99;
    CHECK(Sm8750RpmhArcEnableLevel(&res.gfx, &h) == Sm8750RpmhOk && h == 2);          /* 0, 0x10 (RETENTION) skipped */
    Sm8750CmdDbArc ret_only = res.gfx;
    ret_only.vlvl[0] = 0x10;
    ret_only.count = 1;
    CHECK(Sm8750RpmhArcEnableLevel(&ret_only, &h) == Sm8750CmdDbNoLevel);
    const Sm8750CmdDbArc device_gfx = {0x30050, {0x0, 0x30, 0x40}, 3};                /* the tablet: gfx.lvl 1 as Linux sends */
    CHECK(Sm8750RpmhArcEnableLevel(&device_gfx, &h) == Sm8750RpmhOk && h == 1);

    Rsc *m = rsc_new();
    Sm8750RpmhIo io = rsc_io(m);
    Sm8750RpmhHost host;
    const uint32_t both[2] = {res.gfx.addr, res.gmxc.addr};
    Sm8750RpmhHostInit(&host, &io, &res);
    CHECK(Sm8750RpmhHostGx(&host, 0) == Sm8750RpmhOk && m->nsent == 0);              /* off and not held: nothing */
    CHECK(Sm8750RpmhHostGx(&host, 1) == Sm8750RpmhOk && host.gx_on == 1 && host.gfx_hlvl == 2 && host.gmxc_hlvl == 2);
    check_sent(&m->sent[0], 2, 3, both, (const uint32_t[]){2, 2});
    CHECK(Sm8750RpmhHostGx(&host, 1) == Sm8750RpmhOk && m->nsent == 1);              /* held: nothing */
    CHECK(Sm8750RpmhHostGx(&host, 0) == Sm8750RpmhOk && host.gx_on == 0);
    check_sent(&m->sent[1], 2, 3, both, (const uint32_t[]){0, 0});
    CHECK(host.held == 0);                                                            /* the other votes' word untouched */
    check_host_rules(m, &res);

    Spec no_gmxc = Default;
    no_gmxc.gmxc = 0;
    load(&no_gmxc);
    CHECK(!Sm8750RpmhResourcesParse(db, &res) && !res.gmxc.count);
    Rsc *m2 = rsc_new();
    Sm8750RpmhIo io2 = rsc_io(m2);
    Sm8750RpmhHostInit(&host, &io2, &res);
    CHECK(Sm8750RpmhHostGx(&host, 1) == Sm8750RpmhOk && host.gmxc_hlvl == 0);
    check_sent(&m2->sent[0], 1, 1, (const uint32_t[]){res.gfx.addr}, (const uint32_t[]){2});
    CHECK(Sm8750RpmhHostGx(NULL, 1) == Sm8750RpmhArgument);
    free(m);
    free(m2);
}

int main(void)
{
    test_malformed();
    test_resources();
    test_levels();
    test_encoding();
    test_write_refusals();
    test_host_policy();
    test_host_gx();
    test_host_idle();   /* UniXNU-piano */
    test_host_suspend();
    puts("PASS: SM8750 RPMh GPU resources and host vote policy");
    return 0;
}
