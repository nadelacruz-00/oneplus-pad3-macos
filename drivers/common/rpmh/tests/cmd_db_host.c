// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host test of the command database's lookups (CmdDb.h), built as C and as C++.
#include <stdio.h>
#include "CmdDbImage.h"

static int failures;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)

static uint8_t db[Sm8750CmdDbBytes];
static uint8_t *bcms, *arcs, *vrms;

// Bus clock managers, rails, an unknown type, regulators, and a slave behind the end of the list.
static void build(void)
{
    static const uint16_t cx[16] = {0, 0x10, 0x40, 0x80, 0xc0, 0x100, 0x140, 0x180, 0x1a0, 0x1c0, 0x1e0};
    static const uint16_t gfx[16] = {0, 0x32, 0x34, 0x38, 0x3c, 0x40, 0x50, 0x80, 0x90, 0xc0, 0xe0, 0x100, 0x140, 0x1a0, 0x1c0, 0x1c4};
    static const uint16_t big[17] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16}, first[16] = {0x10}, zeros[16] = {0};
    static const CmdDbImageBcm sn4 = {530000, 8, 3, 0};
    const CmdDbImageEntry bcm[] = {{"SN4", 0x50020, &sn4, 8}, {"SN7", 0x50024, &sn4, 7}, {"MM1", 0x5002c, 0, 0}};
    const CmdDbImageEntry arc[] = {{"cx.lvl", 0x30000, cx, 32}, {"gfx.lvl", 0x30050, gfx, 32}, {"cx.lvlxy", 0x30060, cx, 22},
                                   {"big.lvl", 0x30070, big, 34}, {"one.lvl", 0x30080, first, 32}, {"zero.lvl", 0x30090, zeros, 32},
                                   {"none.lvl", 0x300a0, 0, 0}};
    const CmdDbImageEntry other[] = {{"pdc.seq", 0x60010, 0, 0}}, late[] = {{"late.lvl", 0x300b0, cx, 32}};
    const CmdDbImageEntry vrm[] = {{"ldof3", 0x40c00, 0, 0}, {"smpi7", 0x40600, 0, 0}};
    memset(db, 0, sizeof db);
    bcms = cmd_db_image_slave(db, Sm8750CmdDbSlaveBcm, bcm, 3);
    arcs = cmd_db_image_slave(db, Sm8750CmdDbSlaveArc, arc, 7);
    cmd_db_image_slave(db, 6, other, 1);
    vrms = cmd_db_image_slave(db, Sm8750CmdDbSlaveVrm, vrm, 2);
    cmd_db_image_slave(db, 1, other, 1);
    cmd_db_image_slave(db, Sm8750CmdDbSlaveArc, late, 1);
    db[8 + 16 * 4] = 0;
}

static void lookups(void)
{
    Sm8750CmdDbEntry e;
    Sm8750CmdDbArc a;
    Sm8750CmdDbBcm b;
    uint32_t level = 0;
    build();
    CHECK(!sm8750_cmd_db_find(db, "ldof3", Sm8750CmdDbSlaveVrm, &e) && e.addr == 0x40c00 && !e.aux_len);
    CHECK(!sm8750_cmd_db_find(db, "smpi7", Sm8750CmdDbSlaveVrm, &e) && e.addr == 0x40600);
    CHECK(sm8750_cmd_db_find(db, "ldof", Sm8750CmdDbSlaveVrm, &e) == Sm8750CmdDbNotFound && !e.addr);
    CHECK(sm8750_cmd_db_find(db, "", Sm8750CmdDbSlaveVrm, &e) == Sm8750CmdDbNotFound);
    CHECK(sm8750_cmd_db_find(db, "ldof3", Sm8750CmdDbSlaveArc, &e) == Sm8750CmdDbCorrupt && !e.addr);

    CHECK(!sm8750_cmd_db_arc(db, "cx.lvl", &a) && a.addr == 0x30000 && a.count == 11 && a.vlvl[10] == 0x1e0);
    CHECK(!sm8750_cmd_db_level(&a, 0, &level) && level == 0);
    CHECK(!sm8750_cmd_db_level(&a, 0x40, &level) && level == 2);
    CHECK(!sm8750_cmd_db_level(&a, 0x41, &level) && level == 3);
    CHECK(sm8750_cmd_db_level(&a, 0x1e1, &level) == Sm8750CmdDbNoLevel);
    CHECK(!sm8750_cmd_db_arc(db, "gfx.lvl", &a) && a.count == 16 && a.vlvl[15] == 0x1c4);
    CHECK(!sm8750_cmd_db_arc(db, "cx.lvlxy", &a) && a.addr == 0x30060);   // 8 characters, unterminated
    CHECK(sm8750_cmd_db_arc(db, "cx.lvlxyz", &a) == Sm8750CmdDbNotFound && !a.addr);
    CHECK(sm8750_cmd_db_arc(db, "big.lvl", &a) == Sm8750CmdDbCorrupt);
    CHECK(sm8750_cmd_db_arc(db, "one.lvl", &a) == Sm8750CmdDbNoLevel && !a.addr && !a.count && !a.vlvl[0]);
    CHECK(sm8750_cmd_db_arc(db, "zero.lvl", &a) == Sm8750CmdDbNoLevel && sm8750_cmd_db_arc(db, "none.lvl", &a) == Sm8750CmdDbNoLevel);
    CHECK(sm8750_cmd_db_level(&a, 0, &level) == Sm8750CmdDbNoLevel);
    CHECK(sm8750_cmd_db_arc(db, "late.lvl", &a) == Sm8750CmdDbNotFound);
    CHECK(sm8750_cmd_db_arc(db, "SN4", &a) == Sm8750CmdDbCorrupt);

    CHECK(!sm8750_cmd_db_bcm(db, "SN4", &b) && b.addr == 0x50020 && b.unit == 530000 && b.width == 8 && b.vcd == 3);
    CHECK(!sm8750_cmd_db_bcm(db, "SN7", &b) && b.addr == 0x50024 && !b.unit && !b.width && !b.vcd);
    CHECK(!sm8750_cmd_db_bcm(db, "MM1", &b) && b.addr == 0x5002c && !b.unit);
    CHECK(sm8750_cmd_db_bcm(db, "SN9", &b) == Sm8750CmdDbNotFound && sm8750_cmd_db_bcm(db, "cx.lvl", &b) == Sm8750CmdDbCorrupt && !b.addr);
}

static void put(uint8_t *at, uint32_t value, unsigned bytes) { memcpy(at, &value, bytes); }

static void damage(void)
{
    static const uint32_t addresses[] = {0, 0x50000, 0x30002, 0x130000};   // none, another type's, unaligned, beyond the type
    Sm8750CmdDbEntry e;
    Sm8750CmdDbArc a;
    for (unsigned i = 0; i < 4; ++i) {
        build();
        put(arcs + 16, addresses[i], 4);
        CHECK(sm8750_cmd_db_arc(db, "cx.lvl", &a) == Sm8750CmdDbCorrupt && !a.addr);
    }
    build();
    memcpy(vrms + 24, "ldof3\0\0", 8);                        // a name twice, in one slave and across two
    CHECK(sm8750_cmd_db_find(db, "ldof3", Sm8750CmdDbSlaveVrm, &e) == Sm8750CmdDbCorrupt);
    memcpy(bcms, "cx.lvl\0", 8);
    CHECK(sm8750_cmd_db_arc(db, "cx.lvl", &a) == Sm8750CmdDbCorrupt);

    build();
    put(db + 8 + 16 + 4, 0xffff, 2);                          // the aux data past the end
    put(arcs + 22, 0xffff, 2);
    CHECK(sm8750_cmd_db_arc(db, "cx.lvl", &a) == Sm8750CmdDbCorrupt);
    build();
    put(db + 8 + 16 * 3 + 6, 0xffff, 2);                      // a table past the end: nothing of the database is taken
    CHECK(sm8750_cmd_db_arc(db, "cx.lvl", &a) == Sm8750CmdDbCorrupt);

    build();
    db[4] ^= 1;
    CHECK(sm8750_cmd_db_arc(db, "cx.lvl", &a) == Sm8750CmdDbUnreadable && sm8750_cmd_db_arc(0, "cx.lvl", &a) == Sm8750CmdDbUnreadable);
}

int main(void)
{
    lookups();
    damage();
    printf(failures ? "cmd_db: %d failures\n" : "cmd_db: all passed\n", failures);
    return failures != 0;
}
