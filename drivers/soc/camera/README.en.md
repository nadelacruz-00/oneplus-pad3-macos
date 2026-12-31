<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
[中文](README.md)

# Camera components

The capture path does not know any particular sensor. A sensor is data, in three places:

- **The chip**: `SensorChip` in `SensorChip.h` is all the path has to know: the identification, the master clock, the order and waits of the three supplies, the picture's size, the lines of a frame, the link's clock, the colour order, the ranges of exposure and gain, and two functions, one that configures and one that writes exposure and gain. The order in which a sensor is powered, identified, started, stopped and switched off is written once, in `SensorDevice`. `SmartSens.h` describes SC1300CS and SC820CS; the header of a chip only one board uses belongs in `camera/` of that board's drivers.
- **The wiring**: `[camera]` of `board.toml`, see the [integration instructions](INTEGRATION.en.md).
- **The lens module**: `kCameraOptics` in `camera/CameraOptics.h` of the board's drivers, a row for each camera with its colour matrix and lens shading tables. The clients list the cameras of this table.

The supplies of a CSIPHY also feed other PHYs: they are raised, never taken away. The sensor's supplies are withdrawn in reverse, and only this driver's vote.

`ErhaiCameraIsp.h` builds on the primitives of `CameraIsp.h` and gives the camera app, the CLI and the CoreMediaIO extension one real-time RAW10 software ISP: lens shading correction, turning upright, gain-adaptive demosaic, white balance, colour correction, tone curve and 420v denoising. The sensor keeps its native readout, without mirror or flip. The `turn` of each frame is the number of quarter turns clockwise that set it upright. It follows from how the sensor is mounted (`mount`) and from gravity, whichever way the screen is turned; while the device lies flat the last one stays.

Lens shading is corrected after the black level is subtracted and before the white balance, in the sensor's own coordinates. `CameraShading.h` holds the gain tables of the stock camera tuning, written by `shading-tables.py`: one for daylight and, where the stock tuning has another for incandescent light, that one too; the white balance interpolates between them. The dimmer the light, the weaker the correction, so that it does not lift the noise in the corners along with the picture; how much weaker follows the stock tuning's lux index and its ranges. The tables cover the sensor's whole field, so another sensor mode needs another `outside` in `CameraOptics.h`.

```sh
python3 shading-tables.py OPD2413_11.C.34_1340_202607031844 CameraShading.h \
    rear=com.qti.tuned.erhaimain.bin front=com.qti.tuned.erhaifront.bin
```

`Sm8750Camera.cpp` integrates these components with CAMSS, CCI/software I²C, SPMI, SMMU and the UserClient. `board-header.py` generates board parameters from the supplied TOML. See [integration instructions](INTEGRATION.en.md) for the complete build and system-volume wiring.

`camera_host.cpp` covers L1–L4, both master clocks, the direction of the turn, failure shutdown, shared-rail retention, SMMU write locking and UserClient frame leases. `camera_sensor_host.cpp` separately validates the power sequence, sensor tables, gain encoding, Bayer phase and rotation.

```sh
make -j4 test OUT=/path/to/output PACKAGE=/path/to/pinned/package BOARD=/path/to/board.toml
```

`CameraIsp.h` and `Sm8750CameraABI.h` originate from UniXNU under BSD-2-Clause-Patent; see `LICENSE` for the copyright notice. SmartSens register data and control encoding retain GPL-2.0-only and the Linux sources' original attribution; these files must not be relabeled BSD.
