/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Copyright (c) 2026, Leo Zhang. All rights reserved. */
/* Piano's sensor facts and the macOS-side policies over the hub's samples (docs/drivers/sensors.md sections 2 and 5): which data types
 * and DSP resources, the accelerometer's axes in the panel's frame, and the display rotation.
 * Portable C, integer only (kernel code builds with -mgeneral-regs-only), no C library; host-tested (tests/erhai_board.c).
 * The kext and the rotation agent use the same functions. */
#ifndef SENSORS_POLICY_H
#define SENSORS_POLICY_H
#include <stdint.h>
#include "SensorsFixed.h"
#include "SensorsOrient.h"
#ifdef __cplusplus
extern "C" {
#endif

/* ---- facts (sources in sensors.md section 2) ---- */
#define PS_GLINK_CHANNEL "fastrpcglink-apps-dsp"   /* sm8750.dtsi fastrpc node; the DSP opens it natively (run 2026-11-11) */
#define PS_QMI_SNS 0x190u                           /* the sensor client service (SSC/QSH), QMI over QRTR */
#define PS_PD_SENSORS 2u                            /* Linux fastrpc.c SENSORS_PD; FASTRPC_IOCTL_INIT_ATTACH_SNS */
#include "ErhaiSensorsBoard.h"
#define PS_TYPE_ACCEL "accel"
#define PS_TYPE_GYRO "gyro"
#define PS_TYPE_MAG "mag"
#define PS_TYPE_PROXIMITY "proximity"
#define PS_TYPE_REGISTRY "registry"

/* Where the DSP sees the FastRPC arena (SSR_ARENA_BYTES): its addresses have 32 bits, the kernel's memory lies above them. */
#define PS_ARENA_IOVA 0x40000000ull

/* ---- accelerometer -> panel edge -> display rotation ---- */
enum {PS_EDGE_NONE = -1, PS_EDGE_TOP = 0, PS_EDGE_LEFT = 1, PS_EDGE_BOTTOM = 2, PS_EDGE_RIGHT = 3};
/* The panel edge that is up for an orientation state (SensorsOrient.h, fed in the panel frame of PS_ACCEL_AXES); flat, face up/down and
 * unknown are PS_EDGE_NONE (keep what is shown). */
int ps_edge_of(int sno_state);
const char *ps_edge_name(int edge);
/* One accelerometer sample: the hub's three floats (m/s^2, bits), mapped and given to the orientation state machine. The new state
 * when it changed, else -1. */
int ps_accel_sample(SnoState *s, const SfxAxes *axes, const uint32_t bits[3], uint64_t now_ms);

typedef struct {
    uint16_t degrees[4];                 /* the rotation for each edge up (TOP, LEFT, BOTTOM, RIGHT): 0, 90, 180, 270 by default */
    uint32_t settle_ms;                  /* an edge must stay up this long (after SensorsOrient's own 250 ms) */
    uint32_t min_interval_ms;            /* between two rotations */
} PsRotationConfig;
void ps_rotation_defaults(PsRotationConfig *c);
typedef struct {
    int rotation;                        /* degrees last asked for, -1 before the first */
    int edge;                            /* the edge seen last, and since when */
    uint64_t edge_since, changed_ms;
} PsRotation;
void ps_rotation_init(PsRotation *r);
/* The rotation to apply now (0/90/180/270), or -1 to keep the current one. locked: the user's rotation lock (keep whatever
 * is shown). */
int ps_rotation_step(PsRotation *r, const PsRotationConfig *c, int edge, int locked, uint64_t now_ms);

#ifdef __cplusplus
}
#endif
#endif
