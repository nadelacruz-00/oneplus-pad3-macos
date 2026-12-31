/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "charging.h"

static int attribute(const char *dir, const char *supply, const char *name, char *out, size_t size)
{
    char path[512];
    snprintf(path, sizeof path, "%s/%s/%s", dir, supply, name);
    FILE *f = fopen(path, "re");
    if (!f)
        return 0;
    char *line = fgets(out, (int)size, f);
    fclose(f);
    if (!line)
        return 0;
    out[strcspn(out, "\n")] = 0;
    return 1;
}

struct charging_supply charging_read(const char *dir)
{
    struct charging_supply s = { .percent = -1 };
    DIR *d = opendir(dir);
    if (!d)
        return s;
    for (struct dirent *e; (e = readdir(d));) {
        char type[32], v[32];
        if (e->d_name[0] == '.' || !attribute(dir, e->d_name, "type", type, sizeof type) ||
            (attribute(dir, e->d_name, "scope", v, sizeof v) && !strcmp(v, "Device")))
            continue;
        if (!strcmp(type, "Battery")) {
            if (attribute(dir, e->d_name, "capacity", v, sizeof v))
                s.percent = atoi(v);
            s.filling |= attribute(dir, e->d_name, "status", v, sizeof v) && !strcmp(v, "Charging");
        } else {
            s.external |= attribute(dir, e->d_name, "online", v, sizeof v) && atoi(v) != 0;
        }
    }
    closedir(d);
    return s;
}
