// SPDX-License-Identifier: GPL-2.0-only
#include "AwSysst.h"

#include <cstdio>
#include <cstdlib>

#define CHECK(expr)                                                                       \
    do {                                                                                  \
        if (!(expr)) {                                                                    \
            std::fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #expr); \
            std::exit(1);                                                                 \
        }                                                                                 \
    } while (0)

int main() {
    // #171: amplifier 3 read SYSST 0x0811 (PLL locked, clock stable, boost over-current) before AMPPD was released.
    CHECK(aw88261_sysst_ready(0x0811));
    CHECK(aw88261_sysst_ready(0x0011));
    CHECK(aw88261_sysst_ready(0x4019));   // UVLS, OCDS also set: Linux still counts the amplifier as ready
    CHECK(!aw88261_sysst_ready(0x0000));
    CHECK(!aw88261_sysst_ready(0x0001));  // PLL locked, clock not yet stable
    CHECK(!aw88261_sysst_ready(0x0810));  // clock stable, PLL not locked
    std::puts("aw88261 sysst: 6 checks");
    return 0;
}
