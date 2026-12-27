<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
[中文](README.md)

# SmartSens camera components

`SmartSens.h` provides power sequencing, chip identification, full-size and binned register sequences, exposure/gain and shutdown for SC1300CS and SC820CS. The hardware adapter supplies device-tree parameters through `BoardSensor` and implements bus, reset, MCLK and rail votes through `Ops`. The caller must serialize the entire session across both sensors, not just individual register accesses.

`phyRear`, `phyFront` and `phyPll` are shared PHY supplies; the module never forwards their disable votes to hardware. Sensor supplies are enabled DOVDD → DVDD → AVDD and withdrawn in reverse. `Ops::vote` must withdraw only this driver's vote.

`ErhaiCameraIsp.h` builds on the shared `CameraIsp.h` primitives with a `Sm8750CameraSensor`-indexed sensor parameter table (mounting rotation, lens shading and linear CCM) to provide a single real-time RAW10 software ISP (lens shading correction, 180-degree rotation, gain-adaptive demosaic, AWB, CCM, tone curve and 420v denoising) for the camera app, CLI and CoreMediaIO extension. Sensor configuration retains the native readout (BGGR, no mirror or flip). The output ABI must report BGGR and black level 64, avoiding a second rotation.

Lens shading is corrected after the black level is subtracted and before the white balance. `ErhaiCameraShading.h` holds the gain tables of the stock camera tuning, written by `shading-tables.py`: one for the rear camera and two for the front one (daylight and incandescent light), between which the white balance interpolates. The dimmer the light, the weaker the correction, so that it does not lift the noise in the corners along with the picture; how much weaker follows the stock tuning's lux index and its ranges. The tables cover the sensor's whole field, so another sensor mode needs another `outside` in `erhaiIspSensorParams()`.

```sh
python3 shading-tables.py com.qti.tuned.erhaimain.bin com.qti.tuned.erhaifront.bin ErhaiCameraShading.h
```

`Sm8750Camera.cpp` integrates these components with CAMSS, CCI/software I²C, SPMI, SMMU and the UserClient. `board-header.py` generates board parameters from the supplied TOML. See [integration instructions](INTEGRATION.en.md) for the complete build and system-volume wiring.

`camera_host.cpp` covers L1–L4, full readout, failure shutdown, shared-rail retention, SMMU write locking and UserClient frame leases. `camera_sensor_host.cpp` separately validates sensor tables, gain encoding, Bayer phase and rotation.

```sh
make -j4 test OUT=/path/to/output PACKAGE=/path/to/pinned/package BOARD=/path/to/board.toml
```

`CameraIsp.h` and `Sm8750CameraABI.h` originate from UniXNU under BSD-2-Clause-Patent; see `LICENSE` for the copyright notice. SmartSens register data and control encoding retain GPL-2.0-only and the Linux sources' original attribution; these files must not be relabeled BSD.
