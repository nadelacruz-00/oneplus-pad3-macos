<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
[中文](INTEGRATION.md)

# Native camera integration

## Board input

`[camera]` of `board.toml` is the single source for board parameters: `rails` has each supply once, and a `[[camera.sensor]]` for each sensor gives its position, chip, bus and pins, master clock, reset, PHY, mounting angle and which supplies it uses; `lens` is there only with a focus motor. `board-header.py BOARD OUTPUT` reads only the supplied TOML, without built-in board defaults. One sequence lock serializes all sensors. These are the two of `boards/erhai/board.toml`.

Rear: CCI0 master 1, address 0x36, GPIO115/116, MCLK1/GPIO90, reset PPID 0x88c, PHY4 at 600 MHz. Front: software I²C GPIO4/5, address 0x10, MCLK4/GPIO93, reset TLMM7, PHY5 at 368 MHz. Both use four lanes and 24 MHz MCLK.

Sensor rails: DOVDD ldob4/1800 mV; rear DVDD ldoi1/1200 mV, front DVDD ldob11/1200 mV; AVDD ldob16/2800 mV; rear focus motor ldob9/2800 mV, accepted up to 3008 mV because something else holds it at 2960 mV on some tablets. Shared rails: rear ldoi3/880 mV, front ldof1/880 mV, and ldog3/1200 mV for both. Shared rails are enabled as needed and never receive enable=0 on shutdown. The focus motor (CN3927, address 0x0c) gets power together with the rear sensor; only then are the bus pins pulled up and the CCI controller reset, so no supply comes up on a bus in use. When the stream stops, the lens is let down in steps before the supply goes. Clients ask for a lens position with `kSm8750CameraLiveLens`; a motor fault does not stop the video.

## Automatic build and packaging

The camera driver, dedicated app and CLI are already part of the full desktop build. Prepare the inputs in the [build guide](../../../docs/BUILD.en.md), then run from the repository root without editing the build scripts:

```sh
tools/build desktop --inputs /path/to/inputs --output /path/to/build --esp --persistent-data --reset-after 0
```

This command generates images and installation files on the host. The camera stages are listed below; `output` is the directory outside the repository selected by `--output`:

1. `tools/build:extra_drivers()` compiles directly against the in-tree common headers, SPMI/CmdDb headers, and `drivers/common/kext/NativeKextGlue.cpp`.
2. `tools/build-support/drivers.py:extra_driver('camera')` generates `ErhaiCameraBoard.h` from the board TOML, compiles the kext with `compile_driver`, writes `output/native-kexts/Sm8750Camera/` and publishes the descriptor.
3. `tools/build-support/collection.py` already includes `Sm8750Camera` in `MODULES`. Bundle `org.erhai.driver.Sm8750Camera` depends on `ARMPlatformStandIn`, `Sm8750Gpu` and `Sm8750Sensors` (which way is up) and uses the existing collection readback dependency checks.
4. `tools/build-support/utilities.py` invokes `userland/camera/build.py` and `userland/camera-extension/build.py` to compile and sign the app, CLI and `ErhaiCameraExtension.systemextension`, producing `output/utilities/install/` and `output/utilities/install.tar`.
5. `tools/build-support/desktop.py` automatically places the installation entries in the read-only Project image and merges the final signed executable CDHashes into the desktop TrustCache through `utilities.py:trust()`.

With an existing kernel build directory, `tools/build camera --inputs /path/to/inputs --output /path/to/build` updates the extra driver artifacts. `tools/build utilities` with the same input and output arguments updates the userspace installation archive. These component targets do not replace the full desktop's KC, volume and TrustCache packaging.

## Driver behavior

Compilation uses the current XNU C++ recipe, arm64e, and the warnings of every other kext (`-Werror`). The common lock header is `drivers/common/smmu/Sm8750SmmuLock.h`; the shared lock and multimedia vote arrays use the existing providers.

DMA uses managed, physically contiguous memory, checking every page with `pmap_valid_address`. Memory can be reserved at startup without camera MMIO. This implementation does not map the `camera`/`camera-2` reserved ranges directly and needs no new reserved-memory entry. ISP runs in userspace; the kernel performs no floating-point processing.

The service needs no boot argument, and a request for a position without a camera returns "no device". Once published it waits for client requests, and an authorized UserClient may optionally set `AntiBandingHz` (`0`, `50`, or `60`) before starting a live stream. The output keeps the sensor's own colour order, with black level 64; the userspace ISP sets it upright by the `turn` of each frame. Both sensors of the tablet run 2x2 binning (rear 2104x1560, front 1632x1224, about 30 fps). Test patterns are unimplemented and explicit requests fail rather than returning scene frames as patterns.

Live streaming publishes every sensor frame (~30 fps in binning mode) using two alternating DMA targets inside the 16 MiB early reserve: once a `BUF_DONE` completes, the driver arms the other target immediately while the CPU consumes the completed one, and drains any in-flight target before disabling the write master. The stop line `live: stopped …` appends `sof`, `bufdone`, `missed` (frames the hardware did not write), `slotfull` (frames dropped with all three slots occupied), `drained` (the in-flight target waited for before stopping, not published), and `targets`.

## Dedicated app, CLI, and CoreMediaIO extension

The staged installation includes `Applications/ErhaiCamera.app`, `usr/local/bin/erhai-camera`, `usr/local/libexec/ErhaiCameraExtension.systemextension`, and `Library/LaunchDaemons/org.erhai.camera.extension.plist`. The full desktop recipe places them in the read-only project image with CDHashes merged into the Static TrustCache. Compilation and linking target arm64e through the container compiler and native `ld64-957.1` Mach-O linker. Both the app/CLI and `ErhaiCameraExtension.systemextension` share `drivers/soc/camera/ErhaiCameraIsp.h` (built on `CameraIsp.h` primitives and the board's `CameraOptics.h`) for one real-time demosaic, AWB, CCM and tone-mapping pipeline: the app, which carries `org.erhai.camera.client` to access the driver, and the CLI, which needs root for it, render BGRA, while `ErhaiCameraExtension.systemextension` runs on demand as a first-party LaunchDaemon under `_cmiodalassistants` to expose both built-in cameras (`Front Camera` as default and `Back Camera`) to CoreMediaIO apps as BT.709 `420v` (with denoising) or `BGRA`, returning an immediate device-in-use error without interrupting an active stream when the single-stream kernel driver is already busy, and applying `AntiBandingHz` (`0`, `50`, or `60`) from `/Library/Preferences/org.erhai.camera.extension.plist` (falling back to the system region in `/Library/Preferences/.GlobalPreferences.plist`, then `50`).

The app provides front/rear selection, continuous frame preview and PNG saving. The CLI supports `--probe`, `--rear PNG`, `--front PNG`, `--frames N` and `--lens 0-1023`; `--frames` captures N frames and saves only the final frame, without producing a video; the rear camera focuses by itself while it streams, and the CLI prints when each search began and ended, the lens position and the sharpness; `--lens` keeps the rear lens at a position instead.

CLI `--probe` starts both sensors and takes frames; it is not the L1 survey. Closing the window cancels reception and waits for worker cleanup. Kernel clientClose also waits for power-down and returns an error on timeout instead of claiming completion. Actual DMA faults retain quarantined resources so memory cannot be freed while hardware may still access it.

## Support boundaries

The current path provides capture from both sensors with a userspace ISP, focuses the rear camera by the contrast of the picture (`ErhaiCameraFocus.h`, shared by the app, the CLI and the extension; the front camera has a fixed-focus lens) and exposes both the front and rear cameras to macOS apps through the CoreMediaIO extension (one active stream at a time, with immediate busy reporting on the other). Concurrent dual-camera streaming is not yet implemented.

Provenance and licenses are recorded in the top-level [NOTICE](../../../NOTICE) and individual source files. Component details are in this directory's `NOTICE.md`.
