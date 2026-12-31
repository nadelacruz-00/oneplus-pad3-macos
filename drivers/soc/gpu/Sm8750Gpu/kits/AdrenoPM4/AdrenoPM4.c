/* SPDX-License-Identifier: MIT */
#include "AdrenoPM4.h"

/* Add one bit to make the field's total population odd. */
static uint32_t odd_bit(uint32_t field)
{
    uint32_t parity = 1;
    while (field) {
        parity ^= 1;
        field &= field - 1;
    }
    return parity;
}

AdrenoPM4Status AdrenoPM4Type4(uint32_t reg, uint32_t count, uint32_t *header)
{
    if (!header || reg > 0x3ffff || !count || count > 127 ||
        count - 1 > 0x3ffff - reg)
        return AdrenoPM4InvalidArgument;
    *header = 0x40000000u | count | (odd_bit(count) << 7) |
        (reg << 8) | (odd_bit(reg) << 27);
    return AdrenoPM4Success;
}

AdrenoPM4Status AdrenoPM4Type7(uint32_t opcode, uint32_t count, uint32_t *header)
{
    if (!header || opcode > 127 || count > 0x3fff)
        return AdrenoPM4InvalidArgument;
    *header = 0x70000000u | count | (odd_bit(count) << 15) |
        (opcode << 16) | (odd_bit(opcode) << 23);
    return AdrenoPM4Success;
}
