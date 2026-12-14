<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
# Built-in Display HiDPI Scaling

[中文](hidpi.md)

The built-in 13.2-inch panel (CSOT XN242, 3392×2400 native resolution, 120 Hz) keeps its built-in display identity (`native-gop-display-builtin=1`), preserving the system brightness slider and the Larger Text / Default / More Space scaling icons in Displays settings.

## Scaled Modes and Default Policy

Every mode uses macOS's native 2× Retina backing scale (`backingScaleFactor = 2.0`). The GPU composites the desktop into the 2× backing canvas below, and the four DPU VIG/QSEED4 pipes scale that canvas to the 3392×2400 panel without changing the physical DSI timing.

| Scale | Logical Desktop | 2× GPU Canvas | Presentation |
| --- | --- | --- | --- |
| 150% | 2261×1600 | 4522×3200 | QSEED4 hardware downscale (mode list) |
| 175% | 1938×1371 | 3876×2742 | QSEED4 hardware downscale (icon: More Space) |
| 200% (default) | 1696×1200 | 3392×2400 | 1:1 native zero-copy scanout (icon: Default) |
| 225% | 1508×1067 | 3016×2134 | QSEED4 hardware upscale (icon) |
| 250% | 1357×960 | 2714×1920 | QSEED4 hardware upscale (icon: Larger Text) |

- **Dot pitch**: `NativeGopDisplay::get_dot_pitch` converts the 274 mm panel width using exact `25.4 mm/in` arithmetic (`314 DPI`). That places the 175% mode (`179.7 DPI` effective logical pitch) below macOS 27's `180 DPI` recommendation cutoff, keeping all four native icon recommendations (250% → 225% → 200% → 175%) with 150% available in Show All Resolutions.
- **Display override in the project image**: at build time `tools/build-support/desktop.py` generates the override file from `[display.panel]` and `[display.hidpi]` in [boards/erhai/board.toml](../boards/erhai/board.toml) and places it in the project image at `/opt/erhai/share/Displays/Contents/Resources/Overrides/DisplayVendorID-610/DisplayProductID-8750`; at every boot `image/project-links.sh` makes `/Library/Displays/Contents/Resources/Overrides/DisplayVendorID-610/DisplayProductID-8750` a symbolic link to it. Every update therefore brings the current modes with the boot bundle, without changing anything else on the Data volume or hiding other override files in that directory; no manual setup tool is run on the tablet.
- **Built-in display identity**: on macOS 27, `SkyLight.framework` decodes a built-in display's `ProductAttributes.ProductID` as little-endian ASCII `"A"` followed by decimal digits. Publishing `"A34640"` (`0x8750 = 34640`) for the built-in panel binds it to this override while leaving external displays on numeric EDID product IDs.

## Hardware Scaling and Clock Headroom

- **Continuous split-pipe phase**: the four source-split pipes (`VIG0..VIG3`, each `848×2400` output) derive their source start, fetch width and initial phase from one shared 21-bit global phase progression so no rounding seam appears between slices.
- **Board-derived limits and SMMU windows**: `drivers/soc/display/dpu/board-header.py` aligns the largest backing canvas in `board.toml` (150%, `4522×3200`) to 128 pixels (`4608×3200`) and sizes each of the four DPU SMMU surface windows to `64 MiB` (including four trailing zeroed guard pages).
- **Shadow-register cache and 200% invariance**: boot register state is captured before serving flips. Default 200% writes zero QSEED registers and follows the same flip and composition path as unscaled native scanout; scaled modes write QSEED registers only on geometry transitions, panel wake or rollback, with zero scaler writes on same-geometry buffer swaps.
- **DPU core clock headroom**: the bootloader leaves `DISP_CC_MDSS_MDP_CLK` at SM8750's highest operating point, `575 MHz` (`disp_cc_pll0 = 1725 MHz` divided by 3, MMCX `NOM_L1`). Under the mainline Linux [linux-sm8750](https://github.com/yzddmr6/linux-sm8750) formula in `dpu_plane.c` (`_dpu_plane_calc_clk`) and `dpu_core_perf.c` (`clk_inefficiency_factor = 105`), the worst-case 150% vertical downscale (`src_h = 3200 → dst_h = 2400`, `dst_w = 848`, `vtotal = 2658`, `120 Hz`) requires `360.64 MHz` raw (`378.67 MHz` adjusted), leaving `34.1%` headroom below `575 MHz`.

## Fallback Path and Scanout Capture

- **Visible CPU fallback**: when `Sm8750Dpu` refuses a scaled frame or disables flips after a hardware error, `NativeGopDisplay` increments `hardware-scale-refusals`, immediately scales the frame (and any separate cursor overlay) into the boot framebuffer with multithreaded integer bilinear interpolation, restores boot-framebuffer scanout and clears `fUnfinished` so subsequent VBL ticks do not spin retrying `dpuFlip`. Scaled frames delayed only by a GPU fence timeout still retry hardware scanout once the fence retires.
- **Counters and `gop-shot`**: hardware-scaled flips increment the `frames-dpu-scaled` IORegistry property. `gop-shot` (`machdep.native_gop_display_shot`) works in every HiDPI mode, returning the full pre-scale source frame with its `(width, height)` in `GopShotHeader` (for example `4522×3200` at 150%) while preserving `GOP_SHOT_FLAG_FLIPPED` when scanout changes mid-read.
