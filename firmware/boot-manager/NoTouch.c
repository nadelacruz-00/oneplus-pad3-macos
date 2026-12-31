// SPDX-License-Identifier: BSD-2-Clause-Patent
// Staged as ErhaiTouch.c for a board whose board.toml has no [touch]: the menu takes the keys alone.
#include "Internal.h"

EFI_ABSOLUTE_POINTER_PROTOCOL *ErhaiTouchStart(VOID)
{
    return NULL;
}

VOID ErhaiTouchRelease(VOID)
{
}
