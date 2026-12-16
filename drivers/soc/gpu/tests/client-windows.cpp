// SPDX-License-Identifier: BSD-2-Clause-Patent
// The macOS client window table of the 512 GiB aperture (NativeAdrenoPublish.h): windows ascending, page aligned and apart inside the
// 39-bit input; the render server's window holds twice the largest paged mapped-bytes cap; no ordinary or large window smaller than the
// 256 GiB table's; the decoder's at the top; every address attributed to its window; the slot choice and role flags.
#include <cassert>
#include <cstdio>
#include "A830Regs.h"
#include "NativeAdrenoMemory.h"
#include "NativeAdrenoPublish.h"
#include "../Sm8750Gpu/board/Sm8750Gpu.h"

int main()
{
    const uint64_t aperture = A830_GPU_VA_CLIENT_END_512G;
    assert(aperture == UINT64_C(1) << 39 && A830_UCHE_TRAP_ADDR >= aperture);

    // The table Adreno830Start publishes for the 512 GiB aperture (va_start + va_size = its end).
    const NativeAdrenoClientWindow *w = NativeAdrenoClientWindowsFor(aperture);
    assert(w == NativeAdrenoClientWindows512G);
    assert(NativeAdrenoClientWindowsFor(A830_GPU_VA_CLIENT_END_64G) == NativeAdrenoClientWindows64G);
    assert(NativeAdrenoClientWindowsValid(w, A830_GPU_VA_CLIENT_BASE, aperture - 8192));
    assert(NativeAdrenoClientWindowCount(w) == NativeAdrenoMaxClients);
    assert(NativeAdrenoClientWindowsEnd(w) == aperture - 8192);

    // The render server maps every client's surfaces: its window holds the mapped-bytes cap twice on any RAM up to 24 GB.
    const uint64_t cap24 = uint64_t(sm8750_a830_paged_cap_default(UINT64_C(24) << 30)) << 20;
    assert(w[0].start == A830_GPU_VA_CLIENT_BASE && w[0].bytes >= 2 * cap24);
    assert(w[0].bytes >= NativeAdrenoMemoryMaxBytes);

    // No window smaller than the 256 GiB table's (large 2/1/1 GiB, ordinary 4 GiB); the large ones stay overflow windows.
    const uint64_t ordinary = w[NativeAdrenoLargeSlots + 1].bytes;
    assert(ordinary >= UINT64_C(4) << 30 && ordinary >= NativeAdrenoMemoryMaxBytes);
    for (unsigned s = 1; s <= NativeAdrenoLargeSlots; ++s)
        assert(w[s].bytes >= UINT64_C(2) << 30 && w[s].bytes < ordinary && !NativeAdrenoClientRoleFlags(false, false, w, s));
    for (unsigned s = NativeAdrenoLargeSlots + 1; s < NativeAdrenoDecoderSlot512G; ++s)
        assert(w[s].bytes == ordinary && !NativeAdrenoIsDecoderSlot(w, s));
    assert(NativeAdrenoIsDecoderSlot(w, NativeAdrenoDecoderSlot512G) && w[NativeAdrenoDecoderSlot512G].bytes == (UINT64_C(1536) << 20) - 8192);

    // Every window's first and last byte belongs to it; the kernel range and the free gap below the decoder to nobody.
    for (unsigned s = 0; s < NativeAdrenoMaxClients; ++s) {
        assert(NativeAdrenoClientSlotAt(w, w[s].start) == s);
        assert(NativeAdrenoClientSlotAt(w, w[s].start + w[s].bytes - 1) == s);
    }
    const NativeAdrenoClientWindow &last = w[NativeAdrenoDecoderSlot512G - 1];
    assert(NativeAdrenoClientSlotAt(w, A830_GPU_VA_CLIENT_BASE - 4096) == NativeAdrenoMaxClients);
    assert(last.start + last.bytes < w[NativeAdrenoDecoderSlot512G].start);
    assert(NativeAdrenoClientSlotAt(w, last.start + last.bytes) == NativeAdrenoMaxClients);

    // The render server takes slot 0, the decoder its own, everyone else the ordinary windows and then the large ones.
    bool taken[NativeAdrenoMaxClients] = {};
    assert(NativeAdrenoClientSlotFor(true, w, taken) == 0);
    assert(NativeAdrenoClientSlotFor(false, w, taken, true) == NativeAdrenoDecoderSlot512G);
    taken[0] = taken[NativeAdrenoDecoderSlot512G] = true;
    for (unsigned s = NativeAdrenoLargeSlots + 1; s < NativeAdrenoDecoderSlot512G; ++s) {
        assert(NativeAdrenoClientSlotFor(false, w, taken) == s);
        taken[s] = true;
    }
    for (unsigned s = 1; s <= NativeAdrenoLargeSlots; ++s) {
        assert(NativeAdrenoClientSlotFor(false, w, taken) == s);
        taken[s] = true;
    }
    assert(NativeAdrenoClientSlotFor(false, w, taken) == NativeAdrenoMaxClients);
    std::puts("client-windows: PASS");
    return 0;
}
