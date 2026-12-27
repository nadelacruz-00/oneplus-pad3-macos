// SPDX-License-Identifier: BSD-2-Clause-Patent
// The complete tree has already passed AdtNode's length and nesting checks.
static UINT8 *chosen_property(UINT8 *tree, UINTN *pos, UINTN depth, CONST CHAR8 *key, UINTN *length)
{
    UINTN props = U32(tree + *pos), children = U32(tree + *pos + 4);
    *pos += 8;
    BOOLEAN chosen = FALSE;
    UINT8 *value = NULL;
    UINTN bytes = 0;
    for (UINTN i = 0; i < props; ++i) {
        CHAR8 *name = (CHAR8 *)(tree + *pos);
        UINTN n = U32(tree + *pos + 32);
        UINT8 *data = tree + *pos + 36;
        if (depth == 1 && !AsciiStrCmp(name, "name") && n == 7 && !CompareMem(data, "chosen", 7)) chosen = TRUE;
        if (!AsciiStrCmp(name, key)) { value = data; bytes = n; }
        *pos += 36 + ALIGN_VALUE(n, 4);
    }
    if (chosen && value) { *length = bytes; return value; }
    for (UINTN i = 0; i < children; ++i) {
        UINT8 *found = chosen_property(tree, pos, depth + 1, key, length);
        if (found) return found;
    }
    return NULL;
}

static UINT8 *chosen_child_property(
    UINT8 *tree, UINTN *pos, UINTN depth, BOOLEAN in_chosen,
    CONST CHAR8 *child, CONST CHAR8 *key, UINTN *length)
{
    UINTN props = U32(tree + *pos), children = U32(tree + *pos + 4);
    *pos += 8;
    BOOLEAN is_chosen = FALSE;
    BOOLEAN is_target = FALSE;
    UINT8 *value = NULL;
    UINTN bytes = 0;
    UINTN child_size = AsciiStrLen(child) + 1;
    for (UINTN i = 0; i < props; ++i) {
        CHAR8 *name = (CHAR8 *)(tree + *pos);
        UINTN n = U32(tree + *pos + 32);
        UINT8 *data = tree + *pos + 36;
        if (depth == 1 && !AsciiStrCmp(name, "name") && n == 7 && !CompareMem(data, "chosen", 7)) is_chosen = TRUE;
        if (depth == 2 && in_chosen && !AsciiStrCmp(name, "name") && n == child_size && !CompareMem(data, child, child_size))
            is_target = TRUE;
        if (!AsciiStrCmp(name, key)) { value = data; bytes = n; }
        *pos += 36 + ALIGN_VALUE(n, 4);
    }
    if (is_target && value) { *length = bytes; return value; }
    for (UINTN i = 0; i < children; ++i) {
        UINT8 *found = chosen_child_property(tree, pos, depth + 1, is_chosen, child, key, length);
        if (found) return found;
    }
    return NULL;
}

static BOOLEAN reclaimable(CONST EFI_MEMORY_DESCRIPTOR *entry)
{
    if (entry->Attribute & EFI_MEMORY_RUNTIME) return FALSE;
    switch (entry->Type) {
    case EfiConventionalMemory:
    case EfiBootServicesCode:
    case EfiBootServicesData:
    case EfiLoaderCode:
    case EfiLoaderData:
        return TRUE;
    default:
        return FALSE;
    }
}

// Only pages which the board, ABL and final EFI map all grant can enter VM.
// The XNU adoption startup runs after the last firmware instruction, stack
// access and bundle copy. Live transport DMA is allocated as reserved memory.
static BOOLEAN finalize_outside(
    UINT8 *out,
    const struct em_run *eligible,
    UINTN eligible_count,
    EFI_MEMORY_DESCRIPTOR *map,
    UINTN bytes,
    UINTN stride)
{
    struct em_run runs[EM_MAX_OUTSIDE];
    UINTN count = 0;
    if (stride < sizeof(*map) || bytes % stride) return FALSE;
    for (UINTN i = 0; i < eligible_count; ++i) {
        UINT64 cursor = eligible[i].base, limit = cursor + eligible[i].size;
        while (cursor < limit) {
            BOOLEAN present = FALSE, held = FALSE;
            UINT64 next = limit;
            for (UINTN off = 0; off < bytes; off += stride) {
                CONST EFI_MEMORY_DESCRIPTOR *d = (CONST VOID *)((UINT8 *)map + off);
                UINT64 start = d->PhysicalStart;
                if (!d->NumberOfPages) continue;
                if (d->NumberOfPages > ((MAX_UINT64 - start) >> EFI_PAGE_SHIFT)) return FALSE;
                UINT64 end = start + (d->NumberOfPages << EFI_PAGE_SHIFT);
                if (start > cursor) { next = MIN(next, start); continue; }
                if (cursor >= end) continue;
                present = TRUE;
                held |= !reclaimable(d);
                next = MIN(next, end);
            }
            if (present && !held) {
                if (count && runs[count-1].base + runs[count-1].size == cursor) {
                    runs[count-1].size += next - cursor;
                } else {
                    if (count == ARRAY_SIZE(runs)) return FALSE;
                    runs[count++] = (struct em_run){cursor, next - cursor};
                }
            }
            cursor = next;
        }
    }
    ZeroMem(out, sizeof(runs));
    CopyMem(out, runs, count * sizeof(*runs));
    return TRUE;
}
