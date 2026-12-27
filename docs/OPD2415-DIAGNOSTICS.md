<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
# OPD2415 diagnostics: commands and measured results

Diagnostic commands for the OnePlus Pad 3 under macOS, with the results from the lab tablet (512 GB, 16 GB RAM). Run them in Terminal on the tablet. They only read data, except where a note says something different. Back to the [README](../README.md).

## 0.17.0 (2026-12-27)

The tablet operated for 71 minutes after the start when these values were read. Upstream changed the `piano_*` names to `sm8750_*` after 0.6.3. Thus the commands in the [0.6.3 section](#063-2026-12-08) do not find the new names.

Do not publish the full output of `ioreg` or `system_profiler`. It can contain serial numbers and network names.

### Version

```sh
cat "/Library/Application Support/onepluspad-2pro-macos/VERSION"
sw_vers
shasum -a 256 /Library/Firmware/WCN7860/bdwlan.elf      # tells which model the installer found
```

| Item | Value |
|---|---|
| Project | 0.17.0, commit `8ba1bacd308c`, built 2026-12-26 |
| macOS | 27.3.1 (26C91) |
| `bdwlan.elf` | `8d7fd146170a4307b1b1c1aaac8acbf2316e740567e6e276ae8a88a470a6f79d`, the OPD2415 file |
| Drivers | 32 `org.erhai.driver.*` extensions, all 0.17.0 |

### Start and last reset

```sh
sysctl machdep.sm8750_last_reset machdep.sm8750_last_panic machdep.erhai_boot_guard
last reboot | head
```

- `last_reset`: `the boot guard's reset: a CPU stopped taking interrupts (SDAM2 0x6e bits 4..7 were 0x50; now 0x00)`.
- `last_panic`: `none: the previous boot left no panic record`.
- `last` shows starts at 19:51 and 19:52, with no shutdown between them.
- `erhai_boot_guard`: `healthy` for the start at 19:52.

Refer to [the finding in the README](../README.md#a-start-that-stopped).

### Screen and GPU

```sh
erhai-bench modes
ioreg -r -c Sm8750Dpu -l -d 1 | grep sm8750-dpu
sysctl machdep.sm8750_gpu_recovery machdep.sm8750_gpu_max_available_mhz machdep.sm8750_gpu_irq_active
```

| Item | Value |
|---|---|
| Panel | CSOT XN242, 119.878 Hz in the 120 Hz mode |
| Modes | 90, 120 and 144 Hz at each scale. 1696×1200 (3392×2400 pixels) at 120 Hz is active |
| Underruns, late latches, latch timeouts, decode errors | 0, 0, 0, 0 |
| GPU maximum clock | 1100 MHz |
| GPU recoveries | 0 |

Nobody recorded a frame trace of a window drag on 0.17.0. To record one, use `sudo erhai-bench trace capture 10` and drag a window for the full 10 s.

### Battery and charging

```sh
ioreg -r -c ErhaiPower -l -w0 -d 1 | grep -E 'LastCharge|ChargeModel|PackTemp|PackVoltage'
```

`LastCharge` is the summary of the last connection that ended, from the connection to the removal of the charger. `Path` is the best path that delivered power: 0 base, 1 fixed 9 V, 2 SUPERVOOC pump, 3 PPS, 4 QC 9 V (`Supply::Path` in `drivers/soc/power/ChargeSupply.h`). `PeakMW` is measured input power in mW.

| Item | Value |
|---|---|
| Charger | USB PD 65 W (20 V, 3.25 A), PPS 3.3 V to 16 V at 3 A |
| `LastCharge` | `Path` 3 (PPS), `PeakMW` 28582, `PPSMV` 9580, `PPSMA` 2900, `DurationMS` 155197 |
| Then, at 98 % | `Path` 1 (fixed 9 V), `PathReason` 12 (pump done), 1.45 A into the battery |
| Battery gauge | 6 cycles, full charge 12271 mAh, design 12350 mAh, 27.0 °C, 4.447 V |

### Stylus

```sh
erhai-pen status
```

The result was `OnePlus Stylo 2: ready`, `scan type 3, chosen by the pen; no error`, with 2713 pen frames and 0 bad frames. On 0.6.3 the controller sent no pen frames.

### Keyboard cover

```sh
ioreg -r -c ErhaiKeyboard -l -d 1 | grep -E 'CoverFirmware|CrcErrors|FailedHIDReports|attached'
```

The cover was attached, with firmware `KA030_B_1.2.0_TP_A_13`, 0 CRC errors and 0 failed reports. The cover also had a Bluetooth LE connection, with the name "OnePlus Pad 3 Keyboard".

### Wi‑Fi and Bluetooth

```sh
sysctl machdep.sm8750_bt_firmware
system_profiler SPAirPortDataType | grep -E 'PHY Mode|Channel|Transmit Rate|Signal'
```

- Wi‑Fi: 802.11ax, 5 GHz, 160 MHz, 2402 Mbit/s link rate, signal −48 dBm.
- Bluetooth: `BTFW.GANGES.2.0.0-00343-PATCHZ-1_DEF`, the same firmware as on 0.6.3.

## 0.6.3 (2026-12-08)

These results are history. They show the state before the fixes in the later versions.

### Display and GPU

#### Commands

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

#### Results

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

### Stylus

#### Commands

```sh
erhai-pen status
erhai-pen on                     # changes state: turns pen scanning on until the next reboot
ioreg -l -w0 | grep -E 'ErhaiPenScan|Active Pen'
ioreg -r -c ErhaiStylusHID -l | head -40
hidutil list | grep -i pen
log show --last 2m --predicate 'eventMessage CONTAINS[c] "NT36536" OR eventMessage CONTAINS[c] "stylus" OR eventMessage CONTAINS[c] "ErhaiPen"'
```

Write or hover with the pen for a few seconds before the `log show`.

#### Results

- Before `on`: `erhai-pen status` = `off`, `ErhaiPenScan = No`. After: `on`, `ErhaiPenScan = Yes`, `ErhaiPenScanError = No`.
- `ErhaiStylusHID` ("NT36536 Active Pen", VID 0x1af4, PID 0x5055, SPI, report interval 8000 µs) is registered, matched and opened by the event system. Its descriptor has tip, barrel, eraser, invert, in-range, X 0..33919, Y 0..23999, pressure 0..16384 and tilt ±60.
- While writing with the pen: no cursor movement, no ink, and **no driver log lines at all**.
- The same OnePlus Stylo 2, charged to 100 %, worked under Ubuntu on the same tablet hours earlier. No LED lights when it is attached magnetically under macOS; that is expected, because macOS does not charge the pen.

Conclusion: the controller accepts the pen-scan command but produces no pen reports. The driver uses the Pad 2 Pro sequence (`0x107f` on / `0x117f` off, written to `0x130950`; see `drivers/board/erhai/touch/StylusHid.h` and `Nt36536.cpp`). The next step is comparing it with the pen-mode setup of the working Linux NT36536 driver.

### Bluetooth

```sh
sysctl -a | grep -i piano_bt
log show --last 1h --predicate 'eventMessage CONTAINS[c] "bluetooth"' | tail -60
```

On 0.6.3: `machdep.piano_bt_firmware: BTFW.GANGES.2.0.0-00343-PATCHZ-1_DEF`. The log shows `bt-path1: H4 controller ready error=0` and `[bluetooth tty] power=1 error=0`, with LE reports flowing. Bluetooth works.
