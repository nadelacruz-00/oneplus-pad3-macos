# Sm8750Rotate

The macOS-side consumers of piano's sensors (Sm8750Sensors, `docs/drivers/sensors.md` section 5a): automatic display rotation with
the keyboard cover's lock and the touch screen and speakers following it, and sensor streams that resume after every
off/on. They are independent of the sensor transport (which waits on Sm8750Power's client API) and are tested on the host now.

**Status: offline, host-tested code only (2026-11-11).** Sm8750Rotate itself is not a kext and nothing has run on the tablet. The headers
are taken in by ErhaiTouch (`erhai-touch-rotate=1`), linked and off by default; `AutoStream` is compiled into
Sm8750Sensors' kext for its level 4 (`sm8750-sensors=4`, `sensors.md` section 5c).
Interfaces: `sensors.md` section 5a.

| File | What | Used by |
|---|---|---|
| `TouchRotation.h` | the touch coordinates under a display rotation (CGDisplayRotation's degrees), latched at touch-down | ErhaiTouch (`erhai-touch-rotate=1`) |
| `AutoRotate.c/.h` | the rotation agent's policy over Sm8750Sensors' `ps_rotation_step`: the cover lock and detach hold, reading back, backoff, rotations by hand, touch | sm8750-rotated |
| `AutoStream.c/.h` | one sensor stream's on/off lifecycle: one request outstanding, no nested close, first events kept, re-arm, timeouts, the hub's error events (Ubuntu's v1.1.1 fix as a rule) | Sm8750Sensors' kext (S4) |
| `daemon/sm8750-rotated.m` | the launchd agent (login window and user sessions): Sm8750Sensors' edge and ErhaiKeyboard's cover in, WindowServer's own rotation out (MonitorPanel's setter by name, read back with the public `CGDisplayRotation`), ErhaiTouch and ErhaiAudio told; inert without the boot argument `sm8750-rotate` | native macOS |
| `daemon/org.erhai.sm8750-rotated.plist`, `daemon/install-sm8750-rotated.sh` | its global LaunchAgent job and the on-tablet install (root) | |
| `tests/` | `auto_host.c` with `stream_tests.h` (ASan/UBSan) | |

Run: `sensors-rotate-host` in `tests/host-tests.toml`. Build the agent: `tools/build-support/rotate.py`. Sources and licences: `UPSTREAM`, `LICENSE` (BSD-2-Clause-Patent).
