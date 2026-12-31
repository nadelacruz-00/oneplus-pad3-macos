// SPDX-License-Identifier: BSD-2-Clause-Patent
// A command database for host tests: Sm8750CmdDbBytes of zeros, then one slave after another. Little-endian hosts only.
#pragma once
#include <string.h>
#include "../CmdDb.h"

typedef struct CmdDbImageEntry {
    const char *name;
    uint32_t addr;
    const void *aux;
    uint16_t aux_len;
} CmdDbImageEntry;

typedef struct CmdDbImageBcm {
    uint32_t unit;
    uint16_t width;
    uint8_t vcd, reserved;
} CmdDbImageBcm;

// Each slave has 8 KiB for its table and the aux data behind it. Returns the table.
static inline uint8_t *cmd_db_image_slave(uint8_t *db, uint16_t type, const CmdDbImageEntry *entries, unsigned count)
{
    const uint32_t magic = Sm8750CmdDbMagic;
    unsigned slave = 0;
    while (db[8 + 16 * slave]) ++slave;
    const uint16_t header[4] = {type, (uint16_t)(0x2000 * slave), (uint16_t)(0x2000 * slave + 24 * count), (uint16_t)count};
    uint8_t *table = db + Sm8750CmdDbHeaderBytes + header[1];
    uint16_t where[2] = {0, 0};
    memcpy(db + 4, &magic, 4);
    memcpy(db + 8 + 16 * slave, header, sizeof header);
    for (unsigned n = 0; n < count; ++n) {
        uint8_t *p = table + 24 * n;
        where[0] = entries[n].aux_len;
        memcpy(p, entries[n].name, strlen(entries[n].name));
        memcpy(p + 16, &entries[n].addr, 4);
        memcpy(p + 20, where, sizeof where);
        if (where[0]) memcpy(table + 24 * count + where[1], entries[n].aux, where[0]);
        where[1] = (uint16_t)(where[1] + where[0]);
    }
    return table;
}
