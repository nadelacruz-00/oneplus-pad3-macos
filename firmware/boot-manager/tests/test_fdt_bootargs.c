// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host test: the boot menu carries ABL's /chosen/bootargs into Linux's /chosen/erhai,abl-bootargs, where the
// installer environment reads the serial number and lock state after an EFI stub boot.
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "../LinuxFdtTransplant.h"

extern int         fdt_create_empty_tree(void *buf, int bufsize);
extern const void *fdt_getprop(const void *fdt, int nodeoffset, const char *name, int *lenp);

int main(void)
{
    static uint8_t abl[4096], linux_fdt[4096];
    static const char args[] = "androidboot.serialno=28330443 androidboot.vbmeta.device_state=unlocked";
    assert(fdt_create_empty_tree(abl, sizeof(abl)) == 0 && fdt_create_empty_tree(linux_fdt, sizeof(linux_fdt)) == 0);
    int chosen = fdt_add_subnode(abl, 0, "chosen");
    assert(chosen >= 0 && fdt_setprop(abl, chosen, "bootargs", args, sizeof(args)) == 0);
    assert(fdt_add_subnode(linux_fdt, 0, "chosen") >= 0);
    assert(linux_fdt_transplant(abl, linux_fdt) == 0);
    int len = 0;
    const char *got = fdt_getprop(linux_fdt, fdt_subnode_offset(linux_fdt, 0, "chosen"), "erhai,abl-bootargs", &len);
    assert(got != NULL && len == (int)sizeof(args) && memcmp(got, args, sizeof(args)) == 0);

    /* No /chosen in the Linux tree, and no bootargs in ABL's: created, and nothing copied. */
    static uint8_t bare[4096], none[4096];
    assert(fdt_create_empty_tree(bare, sizeof(bare)) == 0 && fdt_create_empty_tree(none, sizeof(none)) == 0);
    assert(linux_fdt_transplant(abl, bare) == 0);
    assert(fdt_getprop(bare, fdt_subnode_offset(bare, 0, "chosen"), "erhai,abl-bootargs", &len) != NULL);
    assert(linux_fdt_transplant(none, linux_fdt) == 0);
    return 0;
}
