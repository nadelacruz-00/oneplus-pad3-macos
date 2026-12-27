// SPDX-License-Identifier: BSD-2-Clause-Patent
// Included by the board MemoryMapLib. SEC builds the live map from ABL's FDT
// before MMU setup; DXE consumers (UniXNU.efi) read the static base table.
#include "ErhaiMemoryFdt.h"
#include "ErhaiBoardReserved.h"

STATIC EFI_MEMORY_REGION_DESCRIPTOR gMemoryDescriptor[MAX_ARM_MEMORY_REGION_DESCRIPTOR_COUNT];
STATIC UINT8 mRegionCount = 0;

static BOOLEAN em_name_eq(const CHAR8 *a, const CHAR8 *b)
{
    while (*a && *a == *b) {
        ++a;
        ++b;
    }
    return *a == *b;
}

static VOID em_format_name(CHAR8 dst[MAX_MEMORY_REGION_NAME_LENGTH], const CHAR8 *prefix, const CHAR8 *suffix, UINT32 idx, BOOLEAN omitZero)
{
    UINTN p = 0;
    while (prefix && *prefix && p + 1 < MAX_MEMORY_REGION_NAME_LENGTH) dst[p++] = *prefix++;
    while (suffix && *suffix && p + 1 < MAX_MEMORY_REGION_NAME_LENGTH) dst[p++] = *suffix++;
    if (!(omitZero && idx == 0U)) {
        CHAR8 digits[12];
        UINTN d = 0;
        UINT32 v = idx;
        do {
            digits[d++] = (CHAR8)('0' + (v % 10U));
            v /= 10U;
        } while (v != 0U && d < sizeof(digits));
        while (d > 0U && p + 1 < MAX_MEMORY_REGION_NAME_LENGTH) dst[p++] = digits[--d];
    }
    while (p < MAX_MEMORY_REGION_NAME_LENGTH) dst[p++] = '\0';
}

BOOLEAN
MapDiagnosticMailbox(UINT64 Base, UINT32 Bytes)
{
    UINT64 PageBytes = ((UINT64)Bytes + 4095ULL) & ~4095ULL;
    if ((Base & 4095ULL) || Bytes < 65536U || Bytes > 0x1000000U || Base > MAX_UINT64 - PageBytes)
        return FALSE;
    for (UINTN i = 0; i < mRegionCount; ++i) {
        EFI_MEMORY_REGION_DESCRIPTOR *region = &gMemoryDescriptor[i];
        UINT64 end = region->Address + region->Length;
        if (Base < end && Base + PageBytes > region->Address)
            return Base >= region->Address && Base + PageBytes <= end &&
                   region->MemoryType == Reserv && region->HobOption != HobOnlyNoCacheSetting;
    }
    if (mRegionCount >= MAX_ARM_MEMORY_REGION_DESCRIPTOR_COUNT - 1U)
        return FALSE;
    EFI_MEMORY_REGION_DESCRIPTOR *dst = &gMemoryDescriptor[mRegionCount++];
    em_format_name(dst->Name, "Diagnostic_Mailbox", NULL, 0U, TRUE);
    dst->Address = Base;
    dst->Length = PageBytes;
    dst->HobOption = AddMem;
    dst->ResourceType = MEM_RES;
    dst->ResourceAttribute = UNCACHEABLE;
    dst->MemoryType = Reserv;
    dst->ArmAttributes = UNCACHED_UNBUFFERED_XN;
    return TRUE;
}

BOOLEAN
BuildDynamicMemoryMap(CONST VOID *Fdt, UINT64 MailboxBase, UINT32 MailboxBytes)
{
    struct em_memory_layout layout;
    if (!em_parse_fdt(Fdt, EM_MAX_FDT_SIZE, kErhaiBoardReserved, ERHAI_BOARD_RESERVED_COUNT, &layout))
        return FALSE;

    UINT32 baseCount = (UINT32)ARRAY_SIZE(mBaseMemoryDescriptor);
    if (baseCount > MAX_ARM_MEMORY_REGION_DESCRIPTOR_COUNT)
        return FALSE;

    struct em_base_region baseRegs[MAX_ARM_MEMORY_REGION_DESCRIPTOR_COUNT];
    for (UINT32 i = 0; i < baseCount; ++i) {
        CONST EFI_MEMORY_REGION_DESCRIPTOR *r = &mBaseMemoryDescriptor[i];
        baseRegs[i].start = r->Address;
        baseRegs[i].end = r->Address + r->Length;
        baseRegs[i].base_index = i;
        if (em_name_eq(r->Name, "DXE_Heap")) {
            baseRegs[i].kind = EM_BASE_DXE_HEAP;
        } else if (em_name_eq(r->Name, "Kernel") || em_name_eq(r->Name, "PIL_Reserved")) {
            baseRegs[i].kind = EM_BASE_SPLIT_BOOT;
        } else if (r->HobOption == NoHob || r->HobOption == AddDev ||
                   r->MemoryType == Reserv || r->MemoryType == RtData ||
                   r->MemoryType == RtCode || r->MemoryType == MmIO) {
            baseRegs[i].kind = EM_BASE_OTHER_FIXED;
        } else {
            baseRegs[i].kind = EM_BASE_OTHER_USABLE;
        }
    }

    struct em_fd_plan plan;
    if (!em_build_fd_plan(&layout, baseRegs, baseCount,
                          ERHAI_RAMOOPS_BASE, ERHAI_RAMOOPS_BASE + ERHAI_RAMOOPS_SIZE, &plan))
        return FALSE;
    if (plan.entry_count >= MAX_ARM_MEMORY_REGION_DESCRIPTOR_COUNT)
        return FALSE;

    UINT8 count = 0;
    for (UINT32 i = 0; i < plan.entry_count; ++i) {
        CONST struct em_fd_entry *e = &plan.entries[i];
        EFI_MEMORY_REGION_DESCRIPTOR *dst = &gMemoryDescriptor[count++];
        if (e->source == EM_FD_COPY_BASE) {
            *dst = mBaseMemoryDescriptor[e->base_index];
        } else if (e->source == EM_FD_DXE_HEAP) {
            *dst = mBaseMemoryDescriptor[e->base_index];
            em_format_name(dst->Name, "DXE_Heap", NULL, e->sub_index, TRUE);
            dst->Address = e->start;
            dst->Length = e->end - e->start;
        } else if (e->source == EM_FD_SPLIT_HELD) {
            *dst = mBaseMemoryDescriptor[e->base_index];
            em_format_name(dst->Name, mBaseMemoryDescriptor[e->base_index].Name, "Held", e->sub_index, FALSE);
            dst->Address = e->start;
            dst->Length = e->end - e->start;
        } else if (e->source == EM_FD_SPLIT_BOOT) {
            em_format_name(dst->Name, mBaseMemoryDescriptor[e->base_index].Name, "Boot", e->sub_index, FALSE);
            dst->Address = e->start;
            dst->Length = e->end - e->start;
            dst->HobOption = AddMem;
            dst->ResourceType = SYS_MEM;
            dst->ResourceAttribute = SYS_MEM_CAP;
            dst->MemoryType = BsData;
            dst->ArmAttributes = WRITE_BACK_XN;
        } else if (e->source == EM_FD_ABL_BOOT) {
            em_format_name(dst->Name, "ABL_Boot", NULL, e->sub_index, FALSE);
            dst->Address = e->start;
            dst->Length = e->end - e->start;
            dst->HobOption = AddMem;
            dst->ResourceType = SYS_MEM;
            dst->ResourceAttribute = SYS_MEM_CAP;
            dst->MemoryType = BsData;
            dst->ArmAttributes = WRITE_BACK_XN;
        } else if (e->source == EM_FD_XNU_RAM) {
            em_format_name(dst->Name, "XNU_RAM", NULL, e->sub_index, TRUE);
            dst->Address = e->start;
            dst->Length = e->end - e->start;
            dst->HobOption = AddMem;
            dst->ResourceType = SYS_MEM;
            dst->ResourceAttribute = SYS_MEM_CAP;
            dst->MemoryType = BsData;
            dst->ArmAttributes = WRITE_BACK_XN;
        } else if (e->source == EM_FD_RAMOOPS) {
            em_format_name(dst->Name, "Ramoops", NULL, 0U, TRUE);
            dst->Address = e->start;
            dst->Length = e->end - e->start;
            dst->HobOption = AddMem;
            dst->ResourceType = MEM_RES;
            dst->ResourceAttribute = UNCACHEABLE;
            dst->MemoryType = Reserv;
            dst->ArmAttributes = UNCACHED_UNBUFFERED_XN;
        } else {
            return FALSE;
        }
    }
    mRegionCount = count;

    if (!MapDiagnosticMailbox(MailboxBase, MailboxBytes))
        return FALSE;

    // Ensure ABL's live FDT stays mapped after MMU enable so DXE (DarwinLoader + LinuxFdtTransplant) can read it.
    UINT64 fdtAddr = (UINT64)(UINTN)Fdt;
    UINT64 fdtStart = fdtAddr & ~4095ULL;
    if (fdtAddr > MAX_UINT64 - (UINT64)layout.fdt_total_size)
        return FALSE;
    UINT64 fdtRawEnd = fdtAddr + (UINT64)layout.fdt_total_size;
    if (fdtRawEnd > MAX_UINT64 - 4095ULL)
        return FALSE;
    UINT64 fdtEnd = (fdtRawEnd + 4095ULL) & ~4095ULL;
    struct em_range mapped[MAX_ARM_MEMORY_REGION_DESCRIPTOR_COUNT];
    for (UINT8 i = 0; i < mRegionCount; ++i) {
        mapped[i].start = gMemoryDescriptor[i].Address;
        mapped[i].end = gMemoryDescriptor[i].Address + gMemoryDescriptor[i].Length;
    }
    struct em_range fdtGaps[16];
    em_u32 gapCount = em_subtract_single(fdtStart, fdtEnd, mapped, mRegionCount, fdtGaps, 16U);
    if (gapCount == ~0U || (UINT32)mRegionCount + gapCount >= MAX_ARM_MEMORY_REGION_DESCRIPTOR_COUNT)
        return FALSE;
    for (em_u32 i = 0; i < gapCount; ++i) {
        EFI_MEMORY_REGION_DESCRIPTOR *dst = &gMemoryDescriptor[mRegionCount++];
        em_format_name(dst->Name, "ABL_FDT", NULL, i, TRUE);
        dst->Address = fdtGaps[i].start;
        dst->Length = fdtGaps[i].end - fdtGaps[i].start;
        dst->HobOption = AddMem;
        dst->ResourceType = MEM_RES;
        dst->ResourceAttribute = SYS_MEM_CAP;
        dst->MemoryType = Reserv;
        dst->ArmAttributes = WRITE_BACK_XN;
    }
    return TRUE;
}
