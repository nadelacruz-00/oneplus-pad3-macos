// SPDX-License-Identifier: BSD-2-Clause-Patent
// The tablet's two camera modules.
#pragma once
#include "CameraIsp.h"
#include "CameraShading.h"
#include "Sm8750CameraABI.h"

#define ERHAI_CAMERA_CCM {424, -132, -36, -68, 392, -68, -24, -132, 412}

static const ErhaiIspOptics kCameraOptics[] = {
    // The rear's binned readout is 2104 columns wide where half of the full-size mode is 2080.
    {kSm8750CameraRear, ERHAI_CAMERA_CCM, {kShadingRear, NULL, kShadingRearLux, 8u, 12.0f / 2104.0f}},
    {kSm8750CameraFront, ERHAI_CAMERA_CCM, {kShadingFront, kShadingFrontWarm, kShadingFrontLux, 4u, 0.0f}},
};
