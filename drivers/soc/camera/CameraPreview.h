// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "CameraIsp.h"
// Caller supplies RGB (3 bytes/pixel), work (3 floats/pixel), BGRA (4 bytes/pixel).
// Rotation follows demosaic, so it cannot silently change the Bayer phase.
static inline int erhaiPreview(const uint8_t *raw, uint32_t width, uint32_t height,
    uint32_t stride, uint32_t bayer, uint32_t black, uint32_t scale,
    float *work, uint8_t *rgb, uint8_t *bgra, Sm8750IspStats *stats)
{
    if (!scale) return -1;
    const uint64_t pixels = (uint64_t)(width / 2 / scale) * (height / 2 / scale);
    if (pixels > SIZE_MAX / (3 * sizeof(float))) return -1;
    if (!bgra || sm8750Isp(raw, (size_t)stride * height, width, height, stride, bayer, black, scale,
                           work, (size_t)pixels * 3, rgb, (size_t)pixels * 3, stats)) return -1;
    const uint64_t n = (uint64_t)stats->width * stats->height;
    for (uint64_t i = 0; i < n; ++i) {
        const uint8_t *p = rgb + (n - 1 - i) * 3;
        bgra[i*4] = p[2]; bgra[i*4+1] = p[1]; bgra[i*4+2] = p[0]; bgra[i*4+3] = 255;
    }
    return 0;
}
