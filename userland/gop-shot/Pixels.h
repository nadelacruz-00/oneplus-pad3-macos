// SPDX-License-Identifier: BSD-2-Clause-Patent
// Origin: https://github.com/lenzhang/UniXNU-xiaomipad8pro 751a0a12a6169c1af1d1d9f3e2b7ae2a8bd004cb, adapted for XN242.
#pragma once
#include "GopShot.h"

typedef enum {
    GOP_SHOT_LAYOUT_AUTO,
    GOP_SHOT_LAYOUT_BGRA8,
    GOP_SHOT_LAYOUT_PACKED10,
    GOP_SHOT_LAYOUT_PACKED10_XR,
} GopShotLayout;

static inline uint8_t gop_shot_srgb8(uint32_t sample, uint32_t black, uint32_t white)
{
    const uint32_t codes = white - black, above = sample > black ? sample - black : 0;
    return above >= codes ? 255 : (uint8_t)((above * 255u + codes / 2) / codes);
}

// Input is little-endian B:G:R:A in memory (8:8:8:8 or 10:10:10:2).
// Output is RGBX. Scanout is opaque; the stored alpha bits do not affect the still.
static inline void gop_shot_rgbx(uint8_t pixel[4], GopShotLayout layout)
{
    const uint8_t blue = pixel[0], green = pixel[1], red = pixel[2];
    if (layout != GOP_SHOT_LAYOUT_BGRA8) {
        const uint32_t black = layout == GOP_SHOT_LAYOUT_PACKED10_XR ? 384 : 0, white = layout == GOP_SHOT_LAYOUT_PACKED10_XR ? 894 : 1023;
        const uint32_t word = blue | ((uint32_t)green << 8) | ((uint32_t)red << 16) | ((uint32_t)pixel[3] << 24);
        pixel[0] = gop_shot_srgb8((word >> 20) & 1023u, black, white);
        pixel[1] = gop_shot_srgb8((word >> 10) & 1023u, black, white);
        pixel[2] = gop_shot_srgb8(word & 1023u, black, white);
    } else {
        pixel[0] = red;
        pixel[2] = blue;
    }
    pixel[3] = 255;
}

static inline int gop_shot_decode_reply(GopShotHeader *frame, size_t size, GopShotLayout override_layout,
                                       GopShotLayout *layout)
{
    if (size <= sizeof(GopShotHeader) || size > GOP_SHOT_MAX_BYTES || ((size - sizeof(GopShotHeader)) & 3u) != 0)
        return EPROTO;
    if (!frame || !layout || (override_layout != GOP_SHOT_LAYOUT_AUTO &&
        override_layout != GOP_SHOT_LAYOUT_BGRA8 && override_layout != GOP_SHOT_LAYOUT_PACKED10))
        return EINVAL;
    size_t expected_bytes = 0;
    if (frame->version != GOP_SHOT_VERSION ||
        gop_shot_frame_bytes(frame->width, frame->height, &expected_bytes) != 0 ||
        size != expected_bytes ||
        (frame->flags & ~GOP_SHOT_FLAG_FLIPPED) != 0 ||
        (frame->source != GOP_SHOT_FLIP &&
         (frame->source != GOP_SHOT_BOOT || frame->width != GOP_SHOT_WIDTH ||
          frame->height != GOP_SHOT_HEIGHT || frame->format != GOP_SHOT_BGRA8)))
        return EPROTO;

    GopShotLayout declared_layout;
    switch (frame->format) {
    case GOP_SHOT_BGRA8:
        declared_layout = GOP_SHOT_LAYOUT_BGRA8;
        break;
    case GOP_SHOT_ARGB2101010:
        declared_layout = GOP_SHOT_LAYOUT_PACKED10;
        break;
    case GOP_SHOT_BGR10_XR:
        declared_layout = GOP_SHOT_LAYOUT_PACKED10_XR;
        break;
    default:
        return EPROTO;
    }

    *layout = override_layout == GOP_SHOT_LAYOUT_AUTO ? declared_layout : override_layout;
    uint8_t *pixels = (uint8_t *)(frame + 1);
    for (size_t position = 0; position < size - sizeof *frame; position += 4)
        gop_shot_rgbx(pixels + position, *layout);
    return 0;
}
