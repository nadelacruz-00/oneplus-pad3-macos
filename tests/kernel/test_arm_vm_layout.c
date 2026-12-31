// SPDX-License-Identifier: BSD-2-Clause-Patent
// The kernel's address space (osfmk/arm64/arm_vm_layout.h) with the memory of the supported tablets, and the compressor's share of it.
// LINK_ADDRESS is ARM64_LINK_ADDR of makedefs/MakeInc.def.

#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "arm_vm_layout.h"
#include "vm_compressor_kva_policy.h"

#define KiB(n) ((uint64_t)(n) << 10)
#define MiB(n) ((uint64_t)(n) << 20)
#define GiB(n) ((uint64_t)(n) << 30)

// XNU's constants for 4 KiB pages, without KTRR and ARM_LARGE_MEMORY.
#define VM_MIN_KERNEL_ADDRESS   0xffffffe000000000ULL   // osfmk/mach/arm/vm_param.h
#define VM_MAX_KERNEL_ADDRESS   0xfffffffbffffffffULL
#define LOW_GLOBAL_BASE_ADDRESS 0xfffffff000000000ULL   // osfmk/arm/pmap/pmap.h; C_SLOT_PACKED_PTR_BASE too
#define VREGION1_START          ((VM_MAX_KERNEL_ADDRESS & 0xffffffffffd00000ULL) - KiB(16)) // osfmk/arm/pmap/pmap.c
#define ARM_TT_L1_SIZE          GiB(1)
#define ARM_TT_L2_SIZE          MiB(2)
#define PHYSMAP_SLIDE           GiB(1)                  // arm_vm_init.c: ARM64_PHYSMAP_SLIDE_RANGE
#define PHYSMAP_SLACK           (8 * ARM_TT_L2_SIZE)    // arm_vm_init.c: PTOV_TABLE_SIZE twigs
#define OUTSIDE_MAX             GiB(4)                  // arm_vm_init.c: arm_vm_outside_init()
#define COLLECTION_HEADER       KiB(16)

static void
test_link_address(void)
{
	// The boot maps the kernel from an L2 block's start, which holds the collection's header page.
	assert((LINK_ADDRESS - KiB(16)) % ARM_TT_L2_SIZE == 0);
	// In the first L1 entry, but not at its start: a packed pointer to VM_MIN_KERNEL_ADDRESS reads as NULL.
	assert(LINK_ADDRESS - KiB(16) > VM_MIN_KERNEL_ADDRESS);
	assert(LINK_ADDRESS < VM_MIN_KERNEL_ADDRESS + ARM_TT_L1_SIZE);
}

// The boot's addresses end below the aperture of the memory outside the span, whatever the slide.
static uint64_t
boot_end(uint64_t span, uint64_t framebuffer)
{
	// The collection and what the loader puts behind it take less than 1 GiB: kc-build.py refuses a larger collection.
	const uint64_t top_of_kernel_data = LINK_ADDRESS + GiB(1);
	const uint64_t static_end = top_of_kernel_data + PHYSMAP_SLIDE + span + PHYSMAP_SLACK;

	return arm_vm_boot_end(static_end, span, framebuffer);
}

static void
test_memory_sizes(void)
{
	const uint64_t framebuffer = 3392ULL * 2400 * 4;        // the tablet's panel
	const uint64_t outside = arm_vm_outside_start(LOW_GLOBAL_BASE_ADDRESS, OUTSIDE_MAX, ARM_TT_L1_SIZE);
	// The DRAM above 4 GiB, which the kernel manages as one span: 8, 12, 16 and 24 GB of memory.
	static const uint64_t spans[] = {GiB(6), GiB(10), GiB(14), GiB(22)};

	assert(outside == LOW_GLOBAL_BASE_ADDRESS - OUTSIDE_MAX);
	for (unsigned i = 0; i < sizeof(spans) / sizeof(spans[0]); i++) {
		const uint64_t end = boot_end(spans[i], framebuffer);
		printf("span %2llu GiB: the boot's addresses end %.2f GiB below the aperture of the memory outside\n",
		    (unsigned long long)(spans[i] >> 30), (double)(outside - end) / (double)GiB(1));
		assert(end % MiB(8) == 0 && end < outside);
	}
	// The kernel refuses a span that does not fit (arm_vm_init).
	assert(boot_end(GiB(60), framebuffer) > outside);
}

static void
test_outside_aperture(void)
{
	// Nothing outside: an empty range at the low globals.
	assert(arm_vm_outside_start(LOW_GLOBAL_BASE_ADDRESS, 0, ARM_TT_L1_SIZE) == LOW_GLOBAL_BASE_ADDRESS);
	// Whole L1 entries, whose tables no other mapping shares.
	for (uint64_t length = ARM_TT_L2_SIZE; length <= OUTSIDE_MAX; length += ARM_TT_L2_SIZE * 37) {
		const uint64_t start = arm_vm_outside_start(LOW_GLOBAL_BASE_ADDRESS, length, ARM_TT_L1_SIZE);
		assert(start % ARM_TT_L1_SIZE == 0);
		assert(start + length <= LOW_GLOBAL_BASE_ADDRESS && LOW_GLOBAL_BASE_ADDRESS - (start + length) < ARM_TT_L1_SIZE);
	}
}

static void
test_boot_end(void)
{
	// 2 MiB, 10 MiB for each 256 MiB begun and the frame buffer, to 8 MiB.
	assert(arm_vm_boot_end(0, MiB(256), 0) == MiB(16));
	assert(arm_vm_boot_end(0, MiB(256) + 1, 0) == MiB(24));
	assert(arm_vm_boot_end(MiB(2), GiB(14), MiB(33)) == MiB(600));
}

// The kernel map's claims that are not the compressor's, as the kernel prints them at boot ("port: claim[") with 16 GB of memory.
static const struct {
	const char *name;
	uint64_t size;
} claims[] = {
	{"zones", GiB(12)}, {"zone_meta", 0x5936000}, {"gIOKitPageableFixed", 0x60000000}, {"kmem_io", GiB(1)},
	{"mb", 0x8000000}, {"ipc_kernel_map", 0x4000000}, {"ipc_kernel_copy_map", 0x800000}, {"bsd_pageable", 0x4182000},
	{"bufferhdr", 0x7b8000},
};

static void
test_compressor_limit(void)
{
	// pmap_virtual_region() reserves all below the heap and the low globals' L2 block; the kernel map starts 1 to 512 pages after them.
	const uint64_t heap = VREGION1_START - (LOW_GLOBAL_BASE_ADDRESS + ARM_TT_L2_SIZE + MiB(2));
	uint64_t available = heap;

	for (unsigned i = 0; i < sizeof(claims) / sizeof(claims[0]); i++) {
		available -= claims[i].size;
	}
	// vm_compressor_set_size(): 64 GiB for 16 GB of memory, in segments of 64 KiB and a page, with 8 bytes each in the table.
	const uint32_t wanted = (uint32_t)(GiB(64) / KiB(68));
	const uint32_t segments = vm_compressor_kva_cap_segments(available, wanted, KiB(68), 8, KiB(64), KiB(4));

	printf("heap %.2f GiB: %u compressor segments, %.2f GiB compressed\n", (double)heap / (double)GiB(1), segments,
	    (double)segments * 64 / (double)MiB(1));
	assert(segments >= 255000);
	assert(segments < 1u << 21);    // c_slot_mapping.s_cseg
}

int
main(void)
{
	test_link_address();
	test_boot_end();
	test_outside_aperture();
	test_memory_sizes();
	test_compressor_limit();
	return 0;
}
