# Sm8750Rotate

The macOS-side consumers of piano's sensors (Sm8750Sensors, `docs/drivers/sensors.md` section 5a): automatic display rotation with
the keyboard cover's lock and the touch screen, speakers and volume buttons following it, and sensor streams that resume after every
off/on. They are independent of the sensor transport (which waits on Sm8750Power's client API) and are tested on the host now.

Sm8750Rotate itself is not a kext. The headers are taken in by the drivers named below; `AutoStream` is compiled into Sm8750Sensors' kext
(`sensors.md` section 5c). Interfaces: `sensors.md` section 5a.

| File | What | Used by |
|---|---|---|
| `TouchRotation.h` | the rotation told to the kernel (CGDisplayRotation's degrees) | ErhaiTouch, ErhaiAudio, ErhaiButtons |
| `AutoRotate.c/.h` | the rotation agent's policy over Sm8750Sensors' `ps_rotation_step`: the cover lock and detach hold, reading back, backoff, rotations by hand, touch | sm8750-rotated |
| `AutoStream.c/.h` | one sensor stream's on/off lifecycle: one request outstanding, no nested close, first events kept, re-arm, timeouts, the hub's error events (Ubuntu's v1.1.1 fix as a rule) | Sm8750Sensors' kext |
| `daemon/sm8750-rotated.m` | The launchd agent reads the sensor edge and cover, sets WindowServer's rotation through MonitorPanel, and sends the angle read back via `CGDisplayRotation` to ErhaiTouch, ErhaiAudio and ErhaiButtons at `sm8750-rotate=3`. | native macOS |
| `daemon/org.erhai.sm8750-rotated.plist` | its global LaunchAgent job | |
| `tests/` | `auto_host.c` with `stream_tests.h` (ASan/UBSan) | |

Run: `sensors-rotate-host` in `tests/host-tests.toml`. Build the agent: `tools/build-support/rotate.py`. Sources and licences: `UPSTREAM`, `LICENSE` (BSD-2-Clause-Patent).
