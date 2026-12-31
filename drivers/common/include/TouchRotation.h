/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Copyright (c) 2026, Leo Zhang. All rights reserved. */
/* Origin: lenzhang/UniXNU-xiaomipad8pro@3365412ecd7bfe63fd7a7c83e309a25c8bec6119 (relaxed atomics on cross-thread requested angle) */
/* The display's rotation as sm8750-rotated tells it to the kernel: ErhaiTouch, ErhaiAudio and ErhaiButtons take it. macOS turns the
 * touch reports itself. Header only, C and C++, no C library.
 *
 * The rotation is the one CoreGraphics reports for the panel's display, CGDisplayRotation() (the public CGDisplayConfiguration.h:
 * "the rotation angle of a display in degrees clockwise. A display rotation of 90 degrees implies the display is rotated clockwise
 * 90 degrees, such that what was the physical bottom of the display is now the left side, and what was the physical top is now the
 * right side"). sm8750-rotated reads it back after every change and never tells a rotation that was only asked for. */
#ifndef SM8750_AUTO_TOUCH_ROTATION_H
#define SM8750_AUTO_TOUCH_ROTATION_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* The names ErhaiTouch publishes (docs/drivers/sensors.md section 5a, "ErhaiTouch"). */
#define PAT_FUNCTION "ErhaiTouchRotation"        /* callPlatformFunction: param1 = degrees (uintptr_t), param2 = the caller (C string) */
#define PAT_PROPERTY "erhai-touch-rotation"      /* setProperties (root or the console user): 0, 90, 180, 270; also published */

static inline int pat_valid(uint32_t degrees)
{
    return degrees == 0 || degrees == 90 || degrees == 180 || degrees == 270;
}

/* Written under ErhaiTouch's arbitration lock, read by its frame thread for the pen's angle. */
typedef struct {
    uint32_t requested;
} PatRotation;

/* 1 when taken, 0 for a value that is not a rotation (ignored). */
static inline int pat_request(PatRotation *r, uint32_t degrees)
{
    if (!pat_valid(degrees)) return 0;
    __atomic_store_n(&r->requested, degrees, __ATOMIC_RELAXED);
    return 1;
}

#ifdef __cplusplus
}
#endif
#endif
