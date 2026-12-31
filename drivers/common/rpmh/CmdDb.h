// SPDX-License-Identifier: BSD-2-Clause-Patent
// AOP's command database (cmd-db): the RPMh resources by name, their addresses and what each can be asked for. The layout and the
// rules are Linux's (drivers/soc/qcom/cmd-db.c, rpmhpd.c, interconnect/qcom/bcm-voter.c). CmdDbCopy.h reads it out of memory.
//
// A 144-byte header: u32 version, u32 magic, then 8 slave records of 16 bytes (u16 type, entry table, data area, entry count, ...),
// ended by type 0. The offsets count from the header's end. An entry is 24 bytes: an 8-byte name, two u32 priorities, u32 address,
// u16 aux length, u16 aux offset in the slave's data area.
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SM8750_CMD_DB_PHYS 0x81c60000ull   // sm8750.dtsi aop_cmd_db_mem

enum {
    Sm8750CmdDbBytes = 0x20000,
    Sm8750CmdDbMagic = 0x0c0330db,
    Sm8750CmdDbHeaderBytes = 144,
    Sm8750CmdDbEntryBytes = 24,
    Sm8750CmdDbSlaves = 8,
    Sm8750CmdDbSlaveArc = 3,           // a rail; the type is also bits 31:16 of a resource's address
    Sm8750CmdDbSlaveVrm = 4,           // a regulator or a clock
    Sm8750CmdDbSlaveBcm = 5,           // a bus clock manager
    Sm8750CmdDbMaxLevels = 16,
};

enum {
    Sm8750CmdDbOk = 0,
    Sm8750CmdDbUnreadable = -1,        // no database
    Sm8750CmdDbNotFound = -2,
    Sm8750CmdDbCorrupt = -3,           // out of bounds, a name twice, or not of the type asked for
    Sm8750CmdDbNoLevel = -4,           // a rail with nothing above its first level, or none that reaches the one asked for
};

typedef struct Sm8750CmdDbEntry {
    uint32_t addr, slave, aux_len;
    const uint8_t *name;               // 8 bytes, zero padded
    const uint8_t *aux;                // null: outside the database
} Sm8750CmdDbEntry;

typedef struct Sm8750CmdDbArc {
    uint32_t addr;
    uint16_t vlvl[Sm8750CmdDbMaxLevels];   // the voltage corner of each level a vote can name
    uint32_t count;                        // 0: no such rail
} Sm8750CmdDbArc;

typedef struct Sm8750CmdDbBcm {
    uint32_t addr, unit;               // unit 0: the entry has no aux data
    uint16_t width;
    uint8_t vcd;
} Sm8750CmdDbBcm;

typedef struct Sm8750CmdDbCursor {
    uint32_t slave, entry;
} Sm8750CmdDbCursor;

static inline uint32_t sm8750_cmd_db_le16(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static inline uint32_t sm8750_cmd_db_le32(const uint8_t *p) { return sm8750_cmd_db_le16(p) | sm8750_cmd_db_le16(p + 2) << 16; }

// The entry at the cursor, which starts zeroed: 1, 0 past the last one, or an error.
static inline int sm8750_cmd_db_next(const uint8_t *db, Sm8750CmdDbCursor *at, Sm8750CmdDbEntry *e)
{
    if (!db || sm8750_cmd_db_le32(db + 4) != Sm8750CmdDbMagic) return Sm8750CmdDbUnreadable;
    for (; at->slave < Sm8750CmdDbSlaves; ++at->slave, at->entry = 0) {
        const uint8_t *s = db + 8 + 16 * at->slave;
        const uint32_t type = sm8750_cmd_db_le16(s), table = Sm8750CmdDbHeaderBytes + sm8750_cmd_db_le16(s + 2),
                       data = Sm8750CmdDbHeaderBytes + sm8750_cmd_db_le16(s + 4), count = sm8750_cmd_db_le16(s + 6);
        if (!type) return 0;
        if (count > (Sm8750CmdDbBytes - table) / Sm8750CmdDbEntryBytes) return Sm8750CmdDbCorrupt;
        if (at->entry == count) continue;
        const uint8_t *p = db + table + Sm8750CmdDbEntryBytes * at->entry++;
        const uint32_t aux = data + sm8750_cmd_db_le16(p + 22);
        e->name = p;
        e->slave = type;
        e->addr = sm8750_cmd_db_le32(p + 16);
        e->aux_len = sm8750_cmd_db_le16(p + 20);
        e->aux = aux + e->aux_len <= Sm8750CmdDbBytes ? db + aux : 0;
        return 1;
    }
    return 0;
}

// The one resource of that name, of that slave type. Every lookup leaves *out zeroed when it fails.
static inline int sm8750_cmd_db_find(const uint8_t *db, const char *name, uint32_t slave, Sm8750CmdDbEntry *out)
{
    const Sm8750CmdDbEntry none = {0, 0, 0, 0, 0};
    Sm8750CmdDbCursor at = {0, 0};
    Sm8750CmdDbEntry e = none;
    uint32_t matches = 0;
    int rc;
    *out = none;
    while ((rc = sm8750_cmd_db_next(db, &at, &e)) > 0) {
        unsigned i = 0;
        while (i < 8 && name[i] && e.name[i] == (uint8_t)name[i]) ++i;
        if (!i || name[i] || (i < 8 && e.name[i])) continue;
        *out = e;
        ++matches;
    }
    if (!rc && !matches) rc = Sm8750CmdDbNotFound;
    if (!rc && (matches > 1 || out->slave != slave || out->addr >> 16 != slave || (out->addr & 3) || !out->aux))
        rc = Sm8750CmdDbCorrupt;
    if (rc) *out = none;
    return rc;
}

// A rail and its levels: ascending corners, the first may be 0 (off), zero padded.
static inline int sm8750_cmd_db_arc(const uint8_t *db, const char *name, Sm8750CmdDbArc *out)
{
    const Sm8750CmdDbArc none = {0, {0}, 0};
    Sm8750CmdDbEntry e;
    const int rc = sm8750_cmd_db_find(db, name, Sm8750CmdDbSlaveArc, &e);
    *out = none;
    if (rc) return rc;
    if (e.aux_len > 2 * Sm8750CmdDbMaxLevels) return Sm8750CmdDbCorrupt;
    uint32_t n = 0;
    for (; n < e.aux_len / 2; ++n) {
        const uint16_t vlvl = (uint16_t)sm8750_cmd_db_le16(e.aux + 2 * n);
        if (n && !vlvl) break;
        out->vlvl[n] = vlvl;
    }
    if (n < 2) return *out = none, Sm8750CmdDbNoLevel;
    out->addr = e.addr;
    out->count = n;
    return Sm8750CmdDbOk;
}

// The first level of the rail that reaches the corner.
static inline int sm8750_cmd_db_level(const Sm8750CmdDbArc *arc, uint32_t vlvl, uint32_t *level)
{
    for (uint32_t n = 0; n < arc->count; ++n)
        if (arc->vlvl[n] >= vlvl) return *level = n, Sm8750CmdDbOk;
    return Sm8750CmdDbNoLevel;
}

// A bus clock manager: aux u32 unit, u16 width, u8 clock domain, u8 reserved.
static inline int sm8750_cmd_db_bcm(const uint8_t *db, const char *name, Sm8750CmdDbBcm *out)
{
    const Sm8750CmdDbBcm none = {0, 0, 0, 0};
    Sm8750CmdDbEntry e;
    const int rc = sm8750_cmd_db_find(db, name, Sm8750CmdDbSlaveBcm, &e);
    *out = none;
    out->addr = e.addr;
    if (rc || e.aux_len < 8) return rc;
    out->unit = sm8750_cmd_db_le32(e.aux);
    out->width = (uint16_t)sm8750_cmd_db_le16(e.aux + 4);
    out->vcd = e.aux[6];
    return Sm8750CmdDbOk;
}

#ifdef __cplusplus
}
#endif
