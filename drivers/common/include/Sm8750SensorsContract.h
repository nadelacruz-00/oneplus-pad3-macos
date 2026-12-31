// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

// A file of this unit's sensor pack (SensorsPack.h), for the drivers whose calibration Android keeps beside the sensors'. False while
// the pack is not read, or without the file. The bytes stay for the boot.
extern "C" bool sm8750_sensors_file(const char *path, const uint8_t **bytes, uint32_t *size);

// The edge of the screen that is up: PS_EDGE_* (SensorsPolicy.h), PS_EDGE_NONE while it is not known.
extern "C" int sm8750_sensors_edge(void);
// A camera, while it streams: it needs the edge with the display off and the keyboard cover attached too, where the rotation of the
// screen does not.
extern "C" void sm8750_sensors_want_edge(bool on);
