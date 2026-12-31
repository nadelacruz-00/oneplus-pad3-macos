/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* The chip's firmware files as the wcn7860-firmware service handed them to the driver (../WifiFirmware.cpp). */
#ifndef SM8750_WIFI_FIRMWARE_H
#define SM8750_WIFI_FIRMWARE_H
#include <stddef.h>
#include <stdint.h>

enum {
    Sm8750WifiFwOk = 0,
    Sm8750WifiFwNotReady = -1,   /* the service has not handed the files over yet: the caller tries again later */
    Sm8750WifiFwNotFound = -4,
    Sm8750WifiFwRange = -7,
};

int sm8750_wifi_firmware_stat(const char *name, uint32_t *bytes);
/* `length` bytes of the file at `offset`, straight into `to`. */
int sm8750_wifi_firmware_read(const char *name, uint64_t offset, void *to, size_t length);
#endif
