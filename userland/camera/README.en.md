<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
[中文](README.md)

# Erhai Camera clients

The AppKit window offers front/rear selection, live frame preview and PNG capture into `~/Pictures`. The CLI supports `--status`, `--probe`, `--rear PNG`, `--front PNG` and `--frames N`; `--frames` saves the last of N frames. `--probe` starts each camera and receives one frame. It powers the sensors and is not a read-only register survey.

The clients require Sm8750CameraUserClient ABI 2. Preview follows camera frame delivery without a UI timer duplicating frames; 30 fps requires that rate from the sensor and kernel capture path. Status uses ABI 1 and is available to authorized clients.

The Linux build environment supplies `CC` (Clang), `LD` (a Mach-O linker), `SDK` (macOS SDK path) and `SIGNER` (rcodesign). Both compilation and linking use arm64e, with authenticated relocations supported by the existing Apple linker socket.

```sh
python3 build.py /path/to/output
python3 trust.py base.trustcache /path/to/output/install merged.trustcache
```

The build produces `install/usr/local/bin/erhai-camera` and `install/Applications/ErhaiCamera.app`, ad-hoc signed with the `org.erhai.camera.client` entitlement. Standard `desktop` and `bundle` builds stage both into the read-only project image inside `BOOT.BIN`, updated via `tools/install update` (see [Upgrade](../../docs/INSTALL.en.md#upgrade)); the standalone scripts above are only for developer testing against an existing Data volume (requiring the merged CodeDirectory hashes in the boot TrustCache). No developer certificate or SystemExtension is required.
