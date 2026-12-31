/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* The screen of a tablet that its charger started while it was off. */
#ifndef ERHAI_CHARGING_H
#define ERHAI_CHARGING_H

/* Seconds off the charger before the tablet powers off: UNPLUGGED_SHUTDOWN_TIME of Android's charger. */
#define CHARGING_UNPLUGGED_S 10
/* The backlight goes off this long after the last touch: Android's default display timeout. */
#define CHARGING_LIT_MS 60000

enum charging_next { CHARGING_STAY = -1, CHARGING_START = 0, CHARGING_POWER_OFF = 3 };   /* the exit statuses, for init */

struct charging_supply {
    int percent;     /* -1: not known, the charger firmware does not answer yet */
    int external;    /* a charger or a computer is connected */
    int filling;     /* the battery takes the current */
};

/* The tablet's own power supplies below dir, /sys/class/power_supply: a pen or a keyboard has a battery there too. */
struct charging_supply charging_read(const char *dir);

/* Once a second; unplugged is the caller's count, from 0. */
static inline enum charging_next charging_step(int *unplugged, struct charging_supply s)
{
    *unplugged = s.percent < 0 || s.external ? 0 : *unplugged + 1;
    return *unplugged < CHARGING_UNPLUGGED_S ? CHARGING_STAY : CHARGING_POWER_OFF;
}

#endif
