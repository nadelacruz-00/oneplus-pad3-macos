<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
[中文](README.md)

# Erhai Camera clients

The AppKit window offers front/rear selection, live frame preview and PNG capture into `~/Pictures`. The CLI needs root (`sudo erhai-camera`), because macOS asks for no camera permission on this path; it supports `--probe`, `--rear PNG`, `--front PNG`, `--frames N` and `--lens 0-1023`; `--frames` saves the last of N frames, the rear camera focuses by itself unless `--lens` keeps its lens at a position. `--probe` starts each camera and receives one frame. It powers the sensors and is not a read-only register survey.

The clients require Sm8750CameraUserClient ABI 3. Preview follows camera frame delivery without a UI timer duplicating frames; 30 fps requires that rate from the sensor and kernel capture path.

The Linux build environment supplies `CC` (Clang), `LD` (native `ld64-957.1` Mach-O linker in the build container), `SDK` (macOS SDK path) and `SIGNER` (rcodesign). Both compilation and linking target arm64e.

```sh
python3 build.py /path/to/output
python3 trust.py base.trustcache /path/to/output/install merged.trustcache
```

The build produces `install/usr/local/bin/erhai-camera` and `install/Applications/ErhaiCamera.app`, both ad-hoc signed; only the app carries the `org.erhai.camera.client` entitlement. Standard `desktop` and `bundle` builds stage both into the read-only project image inside `BOOT.BIN`, updated via `tools/install update` (see [Upgrade](../../docs/INSTALL.en.md#upgrade)); the standalone scripts above are only for developer testing against an existing Data volume (requiring the merged CodeDirectory hashes in the boot TrustCache). No developer certificate or SystemExtension is required.
