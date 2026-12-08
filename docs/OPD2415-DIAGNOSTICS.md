<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
# OPD2415 diagnostics: commands and measured results

These are the commands used on the lab OnePlus Pad 3 under macOS 0.6.3 (2026-12-08), with what they showed. Run them in Terminal on the tablet. They are read-only except where noted. Back to the [README](../README.md).

## Display and GPU

### Commands

```sh
erhai-bench modes                                                     # display modes and refresh rates
ioreg -r -c NativeGopDisplay -l | grep -iE "frames-shown|refresh|vblank|hz|mode"
erhai-bench frames 10                                                 # drag a window for the whole 10 s
sudo erhai-bench trace capture 10                                     # drag a window for the whole 10 s
sudo erhai-bench trace capture 10                                     # again, moving only the cursor
sysctl machdep | grep -i piano_gpu                                    # GPU clock limits
```

`trace capture` turns the GPU and display trace rings on for its duration. Use it, not `frames`, for decisions: `frames` counts only distinct content, so pauses in the drag change its result (the lab saw 26–44 fps from `frames` with no driver change).

How to read `trace capture`:

| Field | Meaning |
|---|---|
| `frame_ms` p50 | Time between shown frames: 8.33 = 120 Hz, 16.7 = every other vblank, 25.0 = every third |
| `gpu_render_ms` | GPU time per frame |
| `fence_wait_ms` | Time the display waited for the GPU |
| `flip_latch_ms`, `dpu_latch_us` | Time from flip to the display latching it |
| `gpu_freq_mhz` | GPU clock samples |

### Results

| Measurement | Window drag | Cursor only |
|---|---|---|
| Average fps | 40.1 | 85.1 |
| `frame_ms` p50 | 25.0 ms | 8.34 ms |
| `gpu_render_ms` p50 / p95 | 19.8 / 22.3 ms | 0.64 / 7.4 ms |
| GPU busy | 80.6 % | 28.1 % |
| GPU clock p50 / max | 1050 / 1100 MHz | 967 / 1100 MHz |

- Display timing: `IOMFBDisplayRefresh` min = max = 199999 ticks (8.33 ms at 24 MHz). All modes listed by `erhai-bench modes` are 120 Hz.
- GPU limits: speed bin 2 (`speed-bin 0xe8`), whose stock table tops out at **1100 MHz**; `machdep.piano_gpu_max_available_mhz = 1100`; `piano_gpu_max_mhz = 0` (no user cap). The power policy sets no GPU ceiling, even on battery.

Experiments (window drag):

| Change | Result |
|---|---|
| Baseline, 200 % scale (`frames`) | 41.0 fps |
| Reduce Transparency on (`frames`) | 26.6 fps: worse, reverted |
| Still wallpaper, other apps quit, 200 % (`frames`) | 43.1 fps |
| Same at 225 % (3016×2134, 21 % fewer pixels) (`frames`) | 43.9 fps |
| Same at 225 % (`trace capture`) | 37.4 fps, `gpu_render_ms` p50 **19.9 ms**, GPU at 1100 MHz |

Conclusion: drag frames cost a roughly fixed 20 ms of GPU time, whatever the pixel count, at the maximum clock. The panel description and the vblank timing are correct. Candidates, best first:
1. The GPU and GPU-HTW LLCC system-cache slices may not be activated under macOS (Linux msm activates them).
2. SMMU or page-table stalls in the paged GPU memory mode (`piano-gpu-mem=paged`).
3. A fixed extra pass or cross-queue wait per frame in the Metal-on-Adreno translation.

Compare each change with `trace capture` (drag and cursor-only).

## Stylus

### Commands

```sh
erhai-pen status
erhai-pen on                     # changes state: turns pen scanning on until the next reboot
ioreg -l -w0 | grep -E 'ErhaiPenScan|Active Pen'
ioreg -r -c ErhaiStylusHID -l | head -40
hidutil list | grep -i pen
log show --last 2m --predicate 'eventMessage CONTAINS[c] "NT36536" OR eventMessage CONTAINS[c] "stylus" OR eventMessage CONTAINS[c] "ErhaiPen"'
```

Write or hover with the pen for a few seconds before the `log show`.

### Results

- Before `on`: `erhai-pen status` = `off`, `ErhaiPenScan = No`. After: `on`, `ErhaiPenScan = Yes`, `ErhaiPenScanError = No`.
- `ErhaiStylusHID` ("NT36536 Active Pen", VID 0x1af4, PID 0x5055, SPI, report interval 8000 µs) is registered, matched and opened by the event system. Its descriptor has tip, barrel, eraser, invert, in-range, X 0..33919, Y 0..23999, pressure 0..16384 and tilt ±60.
- While writing with the pen: no cursor movement, no ink, and **no driver log lines at all**.
- The same OnePlus Stylo 2, charged to 100 %, worked under Ubuntu on the same tablet hours earlier. No LED lights when it is attached magnetically under macOS; that is expected, because macOS does not charge the pen.

Conclusion: the controller accepts the pen-scan command but produces no pen reports. The driver uses the Pad 2 Pro sequence (`0x107f` on / `0x117f` off, written to `0x130950`; see `drivers/board/erhai/touch/StylusHid.h` and `Nt36536.cpp`). The next step is comparing it with the pen-mode setup of the working Linux NT36536 driver.

## Bluetooth

```sh
sysctl -a | grep -i piano_bt
log show --last 1h --predicate 'eventMessage CONTAINS[c] "bluetooth"' | tail -60
```

On 0.6.3: `machdep.piano_bt_firmware: BTFW.GANGES.2.0.0-00343-PATCHZ-1_DEF`. The log shows `bt-path1: H4 controller ready error=0` and `[bluetooth tty] power=1 error=0`, with LE reports flowing. Bluetooth works.
