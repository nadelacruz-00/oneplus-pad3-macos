// SPDX-License-Identifier: BSD-2-Clause-Patent
// The charging screen's view of /sys/class/power_supply, and when it powers the tablet off.
#include <assert.h>
#include <stdio.h>
#include <sys/stat.h>

#include "charging.h"

static char root[256];

static void put(const char *supply, const char *name, const char *value)
{
    char path[512];
    snprintf(path, sizeof path, "%s/%s", root, supply);
    mkdir(path, 0755);
    snprintf(path, sizeof path, "%s/%s/%s", root, supply, name);
    FILE *f = fopen(path, "w");
    assert(f);
    fprintf(f, "%s\n", value);
    fclose(f);
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    snprintf(root, sizeof root, "%s/power_supply", argv[1]);
    int unplugged = 0;

    // Nothing answers yet, not even the directory: this is no unplugged charger.
    struct charging_supply s = charging_read(root);
    assert(s.percent == -1 && !s.external && !s.filling);
    for (int i = 0; i < 60; i++)
        assert(charging_step(&unplugged, s) == CHARGING_STAY);

    mkdir(root, 0755);
    put("qcom-battmgr-bat", "type", "Battery");
    put("qcom-battmgr-bat", "capacity", "42");
    put("qcom-battmgr-bat", "status", "Charging");
    put("qcom-battmgr-usb", "type", "USB");
    put("qcom-battmgr-usb", "online", "1");
    put("pen", "type", "Battery");
    put("pen", "scope", "Device");
    put("pen", "capacity", "7");
    put("pen", "status", "Discharging");
    s = charging_read(root);
    assert(s.percent == 42 && s.external && s.filling);
    assert(charging_step(&unplugged, s) == CHARGING_STAY);

    // A pen that charges does not fill the tablet.
    put("pen", "status", "Charging");
    put("qcom-battmgr-bat", "status", "Full");
    s = charging_read(root);
    assert(s.external && !s.filling);

    // A charger that negotiates again is away for a moment; one that was pulled out stays away.
    put("qcom-battmgr-bat", "status", "Discharging");
    put("qcom-battmgr-usb", "online", "0");
    s = charging_read(root);
    assert(s.percent == 42 && !s.external);
    for (int i = 0; i < CHARGING_UNPLUGGED_S - 1; i++)
        assert(charging_step(&unplugged, s) == CHARGING_STAY);
    s.external = 1;
    assert(charging_step(&unplugged, s) == CHARGING_STAY);
    s.external = 0;
    for (int i = 0; i < CHARGING_UNPLUGGED_S - 1; i++)
        assert(charging_step(&unplugged, s) == CHARGING_STAY);
    assert(charging_step(&unplugged, s) == CHARGING_POWER_OFF);
    return 0;
}
