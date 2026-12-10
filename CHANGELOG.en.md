<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
# Changelog

[中文](CHANGELOG.md)

## 0.7.3

2026-12-10

A fix release: with a large window on screen, animations and window composition are back at about 120 fps, and the GPU's load and clock while compositing drop sharply. Upgrade from `0.6.x` or `0.7.x` with `tools/install update`; no reinstall is needed.

- **Frame rate with large windows**: with a full-screen window behind it, an animation in front ran at about 77 fps, the GPU spending about 8.3 ms a frame at its top clock of 1100 MHz. Two Turnip patches decided WindowServer's composition passes as GMEM before the mode selection ran: one for memoryless attachments, which have no memory, and one for framebuffer fetch, which reads the pass's own attachments. Each composition pass draws only a few times, yet GMEM read the whole screen into tile memory and wrote it back. These passes are now left to Turnip's autotuner, which chooses by bandwidth, and the read-back of framebuffer fetch now counts in its bandwidth estimate (this changes the GMEM preferences from #57 and #127). In the same scene the animation reaches about 116 fps, with the GPU at about 2.9 ms a frame and 734 MHz; without a large window, composition drops from about 4.2 ms to 0.8 ms a frame.
- **Composition telemetry**: with `NATIVE_METAL_TIMING=1`, the report counts each commit's screen-size passes and names their target surface, to help diagnose composition problems.

## 0.7.2

2026-12-10

A fix release: fixes the kernel panic at the end of ordinary restarts, powers the display and its link off in system sleep, gives macOS and Ubuntu 123 MiB more usable memory each, fixes Bluetooth after waking from sleep, and adds building on Apple silicon Macs. Upgrade from `0.6.x` or `0.7.x` with `tools/install update`; no reinstall is needed.

- **Kernel panic on restart**: the system and Data volumes were not marked as system mounts, so the first unmount pass of shutdown removed them, launchd then failed to read a shared library and exited, and most ordinary restarts ended in a kernel panic that also cut short the writes pending at shutdown. Both volumes are now unmounted only after init is suspended, as on macOS.
- **Display off in sleep**: in system sleep the panel, the DSI link and the whole display subsystem (MDSS) are powered off, the DISPCC PLLs the display runs on are stopped and the display drops its MMCX sleep vote; on wake the power comes back and the display is rebuilt with the boot configuration.
- **Memory map**: the UEFI memory map is now built from the memory stock ABL actually grants, with the whole ADSP region kept reserved, giving macOS and Ubuntu 123 MiB more each; the two stock no-map regions the mainline device tree lacked are now reserved.
- **Bluetooth after sleep**: the WCN7860 stays powered during sleep and its GENI UART is suspended and resumed as on stock, so scanning and connecting work after wake.
- **Boot menu watchdog**: the main menu, the Tools submenu and the confirmation dialog share one input wait that feeds the watchdog, so staying in the confirmation dialog for about half a minute no longer resets the tablet.
- **Building on macOS hosts**: building on an Apple silicon macOS host is supported (#133, by `EnglandLobster`).
- **Reset cause and panic record**: each boot records how the previous session ended (an ordinary restart, a kernel panic or a hardware reset), and a panic's message and the console before it survive the reset; driver log lines longer than the kernel's line buffer are split.

## 0.7.1

2026-12-09

A fix release: resolves the kernel panic triggered when pairing BLE mice and Classic Bluetooth HID keyboards or mice, adds 256 GB storage support with flexible Android/Linux partition sizing and lossless `boot_a` re-hooking during in-place upgrades, and introduces a guided setup contract for AI agents. Upgrading from `0.6.x` or `0.7.0` uses `tools/install update` directly without repartitioning or losing data.

- **Kernel crash on Bluetooth mice and keyboards (#140, #159)**: once `0.7.0` fixed WCN7860 ATT MTU negotiation, BLE mice finally completed GATT HID setup—only to hit the same instant reboot when spawning `AppleUserHIDDrivers` as Classic BT 3.0 mice (#140). The cross-compiled XNU kernel lacked compiler-emitted signed Block descriptor handling, so when Apple's `IOHIDFamily.kext` passed a `ptrauth_key_asda`-signed descriptor into `_Block_copy` / `_Block_get_descriptor`, the kernel dereferenced the raw pointer and took an immediate data abort. Importing `lateautumn233`'s signed macOS Block descriptor fix resolves crashes on both Classic HID and BLE HOGP mice and keyboards.
- **Metal bridge and 640×480 video encoding**: aligned per-pipe 4-pipe AVC 8-bit line scratch buffer sizes, gated bitstream queueing on `kCmdStart` port acknowledgements, and kept VBR on stage 2 in `Sm8750Video` so `640×480` H.264 hardware encoding works cleanly (PR #160, by `bigshezhang`), and completed Metal unsupported capability/selector checks (PR #154), function attribute classes (PR #155), texture hazard tracking reporting (PR #156), block texture layout registration (PR #157), and resource group membership (PR #158, by `EnglandLobster`).
- **Boot picker watchdog and lossless `boot_a` upgrades**: kept feeding the Gunyah watchdog inside the graphical boot picker's Tools submenu instead of timing out after 32 seconds; `tools/install update` now checks `stage0` and board UEFI alongside the ESP and automatically re-hooks `boot_a` (backing up old `boot_a`, parking the RAM installer during a PMIC SDAM2 `fastboot boot` trial check, flashing with full SHA-256 readback verification, and rolling back both ESP and `boot_a` on failure) so UEFI updates no longer require wiping and reinstalling.
- **256 GB support, custom partition sizing, and AI agent guide**: added 256 GB UFS disk sizing (`--disk-gib 256` / `--disk-sectors`, verified with 12 GB / 16 GB RAM) and custom `--android-gib` / `--linux-gib` partition allocations; added the Chinese [AI agent install and upgrade guide](docs/AGENT-INSTALL.md) so users can point an AI coding assistant at a single URL to walk through building, installing, upgrading, and recovery safely.

## 0.7.0

2026-12-09

Major release: 4K hardware video encoding, BLE GATT link-readiness stability, light-load power & GPU thermal governance, `volfs` Spotlight indexing, and a bilingual touch graphical boot picker. Upgrading from `0.6.x` only updates the boot files on the ESP (`tools/install update`).

- **4K hardware video encoding (`Sm8750Video`)**: promoted the Iris VPU 3.5 driver to in-tree C++ source and wired zero-copy `VideoToolbox` hardware encoding up to 4K for `H.264 (avc1)`, `HEVC 8-bit (hvc1)`, and `HEVC 10-bit Main10 (P010)` (PRs #66–#68, closes #64).
- **Light-load power, CPU DVFS and progressive GPU thermal envelope**:
  - Fixed light-load desktop pinning at the `1.69 GHz` interactive floor and periodic 6-core timer wakeups accumulating across sleep (#141): `coreInteractiveFloorKhz` now gates on the core's active running bit, tightens burst decay to `8 ms`, and clears stale burst history after `>= 2 ms` of idle so both CPU clusters drop back cleanly to `384 MHz` / `1.018 GHz` minimum OPPs.
  - Added a 4-stage progressive `GpuEnvelope` (`80 / 88 / 95 / 105 °C`) coupled with both CPU clusters at Critical thermal load instead of throttling only at `105 °C` (PR #148, by bigshezhang), added `QUANTUM_EXPIRY` rise reevaluation, post-MMIO rate-limit accounting and atomic `CallbackScope` drain on stop (PR #146, by bigshezhang).
  - Skipped per-command-buffer `threadCpuUs()` tracing overhead and transient submit vector allocations when frame capture is disabled (PR #144, by bigshezhang); aligned XO ADC polling with the 60 s cadence and bounded unconfirmed BrickID SUPERVOOC probing to one attempt.
- **Bluetooth BLE stability and H4 framing (`Sm8750Bluetooth`)**: promoted the WCN7860 UART driver to in-tree C++ source; masked unsupported BT 5.4 PAwR bit 40 in `LE_Set_Event_Mask` from `0x2003` features (preventing silent controller ACL RX drops), normalized LE ACL PB flags, and synthesized missing `0x3e/0x07` & `0x3e/0x0c` readiness events for passive BLE 5.0 peripherals—fixing ATT MTU 185 stalls and 30 s `reason=22` disconnects (#74, #123, #151); fixed multi-chunk oversized TX discard draining and fresh `fRxDecoder` resets in `ErhaiBtHciShim` (PR #150, by bigshezhang).
- **`volfs` and Data volume Spotlight indexing**: enabled `CONFIG_VOLFS` with union mount `volfs` parent traversal in XNU VFS (PR #131, by wuyi-levard), resolving `mds` `_oidParentForOid` failures and restoring Spotlight indexing across `/System/Volumes/Data` and user directories.
- **Graphics, Metal, kernel and boot tools**:
  - Exposed a read-only retired-fence `Memstore` page to Turnip (PR #65, by bigshezhang), added lock-free async BO cache aging, on-chip `GMEM` preference for lazy transient attachments and A8XX GMEM outside-render-area tile culling (PR #127, by bigshezhang), sandboxed `MTLCompilerService` shader compilation caching, render encoder state deduplication and `Arc`-retained purgeable placements (PR #120, by bigshezhang).
  - Added privileged `sysctl machdep.gic_spi_counts` per-CPU GIC SPI delivery counters (PR #145, by bigshezhang), `/chosen`-matched BSD root volume publication removing redundant 500 ms waits (PR #147, by bigshezhang), installer v2 identity validation (PR #137, by bigshezhang) and atomic NVRAM snapshot preservation (PR #138, by bigshezhang).
- **Menu bar `ErhaiStatus 2.1` and bilingual graphical boot picker**: switched `ErhaiStatus` to a clean icon-first Retina bar with author attribution inside the popover and added an "Expand All Details" mode showing full CPU/GPU/thermal/display/UFS telemetry; added a dark minimalist EN/ZH touch graphical picker to `UniXNU` (PR #139, by wuyi-levard, closes #107) while preserving all boot safety notices and `.PREV` fallback.
- **In-tree architecture naming**: standardized all promoted in-tree C++ modules (`Sm8750Thermal`, `ErhaiBacklight`, `Sm8750Camera`, `Sm8750Dp`, `Sm8750Torch`, `Sm8750Video`, `Sm8750Bluetooth`, `UfsGpt`/`UfsDmaLayout`, `erhai-thermald`/`erhai-bench`/`ErhaiStatus`) enforced by `tools/pr-check`.

## 0.6.3

2026-12-08

An emergency hotfix and status-bar release: fixes the `0.6.2` regression that polled physical low level on NT36536's falling-edge `GPIO162` interrupt line, causing dead touch after boot and a 100% CPU core spin (#119, #122); redesigns `ErhaiStatus` with a Control Center Bento popover and live network throughput; and fixes interface packet/RX-byte counters under macOS 27 `Skywalk`. Upgrading from `0.6.0`, `0.6.1` or `0.6.2` only updates the boot files on the ESP.

- **Emergency fix — Touch and idle CPU**: `0.6.2` polled `GPIO162`'s physical pin level in `ErhaiTouch`'s wake state machine and worker wait loop, whereas the OnePlus Pad 2 Pro routes NT36536 as `IRQ_TYPE_EDGE_FALLING` with `bias-disable` whose idle pin state rests low. This trapped the worker in an unarmed bit-banged SPI4 polling storm, breaking touch input after boot while saturating a CPU core at idle. `ErhaiTouch` now removes level polling completely, relies solely on TLMM `INTR_RAW_STATUS_EN` falling-edge hardware latching, restores untimed interrupt blocking when idle while preserving post-wake cascade SRAM reload and `GPIO48..51` unblocking (#106), gates synthetic `erhai_touch_inject` on an armed hardware IRQ, and exposes IRQ arm/latch/edge telemetry in `sysctl machdep.erhai_touch_native`. Thanks to `minjeg` (#119 bisection) and `Gydio` (#122).
- **Menu bar and network statistics**: redesigned `ErhaiStatus` with a compact Retina two-line menu bar (`yzddmr6` pill, live `↑/↓` network speed, CPU, memory, and power/battery), a Control Center Bento popover with 30-second sparklines and inline item/interval customization, and fixed `PianoWifiEthernet` / `PianoUsbNet` interface packet and RX-byte accounting under macOS 27 `IFCAP_SKYWALK`.

## 0.6.2

2026-12-08

A fix and performance release: completes the 120 Hz `swap_wait` swapchain timeline contract to lift the 30 fps compositing fallback lock; introduces an 80–102 °C four-stage proportional closed-loop thermal envelope, runqueue-continuous DVFS scheduling and live `ProcessInfo.thermalState` bridging; fixes display-off SUPERVOOC wattage drop and post-wake NT36536 touch loss; and lands an `O(N)` GPU paged-VM alias index, a render-server cross-flip `IOSurface` import cache, hardened fence/Turnip/Metal error contracts and macOS 27.3 kernel syscall ABI fixes. Upgrading from 0.6.0 or 0.6.1 only updates the boot files on the ESP.

- **Display and 120 Hz compositing**: fixed `NativeGopDisplay::swap_wait` returning `kIOReturnBusy` (`0xe00002d5`) across CoreAnimation triple-buffered swapchains and non-zero SkyLight option flags, and fixed the macOS 27.3 `IOMFBSwapRec` `swapID` offset in `swap_submit`, adding wrap-safe timeline retirement and aborted-swap reconciliation so animations no longer fall back to 30 fps (#91).
- **Thermal control and CPU DVFS**: replaced the single 118 °C cliff threshold with an 80 / 88 / 95 / 102 °C four-stage hysteresis-backed proportional ceiling (keeping the full 4.32 GHz / 3.53 GHz hardware ceiling uncapped below 80 °C), bridged `IOPMrootDomain` and an event-driven `erhai-thermald` daemon to update `ProcessInfo.thermalState` (#92), and preserved per-CPU runqueue utilization across context switches with an interactive ~1.69 GHz activity floor strictly subordinate to the thermal ceiling.
- **Fast charging, power and Type-C**: held a 44 µs CPU idle exit-latency vote, uncoalesced high-urgency deadlines and `GPIO163` PDC wake during active SUPERVOOC sessions together with a 3-second VBUS-dip online retention window (cancelled immediately on physical unplug), fixing SUPERVOOC dropping from 45 W to 4 W after the screen turns off (#105); exported thread-safe WCD939x-USBSS DisplayPort Alt-Mode switching from `ErhaiPump` (PR #46, by bigshezhang).
- **Touch and Bluetooth**: `ErhaiTouch` now follows display power transitions, reloads master+slave NT36536 cascade SRAM after the 500 ms TDDI settle window on wake, drains active-low `GPIO162` frames and reads board-specific TLMM reserved ranges so `GPIO48..51` (`SPI4`) is unblocked (#106); the Bluetooth H4 shim adds HFP/eSCO HCI-over-UART routing, controller SCO MTU bounds and Broadcom WBS VSC handling (PR #56, by bigshezhang).
- **Graphics, video and kernel ABI**: replaced the `O(total_spans)` GPU paged-VM alias scan with an `O(N)` per-PFN index, cutting desktop import cost to ~0.055 µs/page (PR #110, by wuyi-levard); retained orphaned render-server `IOSurface` imports across swapchain flips (capped at 256 MiB / 64 entries and wired to `gpu-reclaim`) to avoid per-frame `BoImport`/`BoFree` churn in `WindowServer` (PR #111, by wuyi-levard); enabled Adreno 830 `idle mode 2` with `idle_ddr_level = 8` by default (PR #81, by bigshezhang); hardened 32-bit fence rollover, Turnip staged capacity recovery and failed command-buffer signal completion; admitted H.264 streams with `gaps_in_frame_num_value_allowed_flag=1` on the Iris VPU (PR #109, by EnglandLobster); and fixed macOS 27.3 `pipe2`, `FD_CLOFORK`, `fchflagsat`, `fsctlat`, PMIC RTC carry retries and orderly reboot restart reasons.
- **Boot, tools and build system**: matched the RAM installer serial port by tablet serial on macOS hosts (PR #108, by EnglandLobster); cleaned retired coexistence launcher files and diverted legacy `boot_a`-overwriting icons in Ubuntu's `boot-switch` installer; added the `erhai-torch` CLI alias; decoupled per-driver build cache keys and incremental kernel header refreshes, and structured Issue/PR templates and `tools/pr-check` architectural invariants.

## 0.6.1

2026-12-07

A fix release: fixes the screen staying black after waking from the first deep sleep on 0.6.0; moves UFS storage to 31-slot interrupt-driven async I/O with a zero-copy concurrent block path, matching Linux sequential read throughput on the same hardware; and adds sleep clock/domain power-downs, per-context GPU hang isolation, a −60 dB audio volume curve and unified installed-OS detection. Upgrading from 0.6.0 only updates the boot files on the ESP.

- **Sleep and wake**: fixed 0.6.0 waking to a black or frozen screen after its first `s2idle` sleep because dropping `mmcx.lvl` lost the display pipeline state configured by UEFI; `mmcx.lvl` is now kept across sleep so the panel resumes cleanly at 120 Hz. The backlight driver joins the IOKit power tree, turns off both KTZ8868 lamps synchronously with register readback before sleep, and keeps them off across dark wakes. During sleep, DPU scanout stops and the GPU display floor is dropped (PR #50, by bigshezhang), Wi‑Fi PCIe0 clocks and GDSCs (PR #43, by bigshezhang), USB30 clocks (PR #44, by bigshezhang) and UFS clocks (PR #48, by bigshezhang) are gated, and GPU slumber sends a zero bandwidth/frequency request; ADSP IPCC doorbells are drained in `s2idle` without waking the system, reopening the cover cancels an in-progress lid sleep, and stale keyboard wake latches are cleared (also thanking bigshezhang for the 0.6.0 sleep RPMh/PDC series in PRs #49, #87, #88 and #89). The SoC still does not reach CX power collapse, so standby drain remains higher than stock.
- **Storage**: the UFS driver moves from single-command polling to interrupt-driven 31-slot asynchronous submission (up to 1 MiB scatter-gather per command, a 44 µs CPU exit-latency vote, direction-specific DMA cache maintenance and READ(10)/WRITE(10) LBA bounds checks), paired with a 31-deep unordered `NativeRamBlock` queue and a page-aligned zero-copy fast path with barrier-drained dual cache flushes on sync, sleep and shutdown. Sequential 1 MiB QD8 reads rise from about 1.38 GB/s to about 4.35 GB/s (99% of Linux on the same tablet), sequential writes from about 526 MB/s to about 2.55 GB/s, and 4 KiB QD32 random reads from about 16k IOPS to about 107k IOPS.
- **Video**: zero-copy direct `IOSurface` output is active from the first frame with write locking; HEVC Open-GOP streams starting at CRA or BLA frames are admitted, dropping initial RASL leading frames cleanly.
- **Graphics**: GPU hangs are isolated to the faulting context and orphaned slots reclaimed while healthy apps and `WindowServer` keep running; CX is power-cycled when the GMU cannot stop during recovery.
- **Audio**: the output volume curve follows a −60..0 dB logarithmic scale for smooth low-volume steps.
- **Boot and multi-boot**: `UniXNU.efi` computes the installed-OS bitmap once in UEFI and passes it to both macOS and Ubuntu via the device tree so the boot menu and `boot-switch` hide or refuse uninstalled targets; `INSTALL` now documents that `boot-switch` writes its one-shot request to PMIC SDAM2.

## 0.6.0

2026-12-07

Major release: the menu bar and smoothness. A new menu bar app; hardware video decoding extends to 4K, VP9 and AV1; Wi‑Fi connects with 5 GHz 802.11ax by default; the display presents frames on the panel's vertical sync, and the CPU clock follows the scheduler in real time; the boot mailbox moves into the PMIC, so requests to switch systems are no longer lost now and then; system sleep is stable. Upgrading from 0.5.0 or earlier requires a reinstall.

- **Menu bar**: a menu bar app that appears at login. It shows CPU load and clocks, memory, the charging protocol, input power and battery charge or discharge power; restarts into Ubuntu or Android in one click; checks anonymously for a new release at most once a day and shows the release notes and how to upgrade. The charging protocol and power are published through the standard macOS `AdapterDetails` and `PowerTelemetryData`, so other monitoring tools read them too.
- **Video**: the decoder declares the hardware's own limits (from Linux iris's SM8750 platform data) instead of 1080p and HEVC level 4.0, and adds VP9 and AV1 hardware decoding. 4K H.264 and HEVC Main 10, 1080p and 4K VP9 and 1080p AV1 match the software decoder's reference frame by frame. A decoding session's memory is allocated when it opens and freed when it closes instead of reserving 256 MiB at boot; compatible IOSurfaces are written by the decoder directly, without a copy; minimum output buffers, VP9 and AV1 hidden frames, empty output frames and large `hvcC` boxes follow Linux iris (PRs #20, #70, #71, #72 and #86, by bigshezhang). The default media routing service stays available, which fixes Safari failing to play videos with sound (by EnglandLobster).
- **Wireless**: Wi‑Fi associates with 5 GHz 802.11ax (HE80/HE160) by default with BA256 block-ack windows, and reports the negotiated PHY mode, width, MCS, spatial streams and rate to the system; the data path sizes its rings as Linux ath12k does and adds DMA barriers, batched receive refills, inline transmit completion and budgeted polling (PR #103, by EnglandLobster); enqueueing wakes the transmit worker at once (by EnglandLobster). Bluetooth is woken by the UART interrupt instead of polling every millisecond, with a 32 KiB buffer that holds a full-MTU A2DP audio frame (by bigshezhang).
- **Display and graphics**: the display driver presents frames on the DPU's hardware vertical sync and, as GopFramebuffer does, reports them to WindowServer through `relbufinfo` and vblank notifications, so composition is timed by the panel's vertical sync; when a frame's fence is about to miss the next vertical sync, the GPU clock is raised for it. Display hold waits for a presented frame's fences per ring (PRs #59, #60 and #61, by bigshezhang); on a GPU fence timeout the last frame stays on screen instead of flashing black (by bigshezhang). The Metal driver moves to `/System/Library/Extensions`, so Safari's GPU process is no longer refused by its sandbox and sent back to CPU rendering (by bigshezhang); shaders compile out of process in `MTLCompilerService`, no longer clashing with apps that bring their own LLVM such as Blender, and `MTLGPUFamilyMac2`, barycentric coordinates, fat AIR loading and the shader cache are filled in. Turnip uses on-chip GMEM for passes that read their own input attachments and for bandwidth-amplifying small passes (PR #57, by bigshezhang), and takes upstream's autotune and fence-watcher priority fixes.
- **CPU clocks**: the CPU clock is chosen at scheduler context switches the way Linux schedutil does and written straight through the SCMI fast channel, instead of being sampled every 100 ms.
- **Audio**: playback is driven by the periods the ADSP returns, which also advance its timestamps; the former second clock and software queue are gone, so clock drift no longer pads silence or drops frames. ADSP doorbells wake the driver by interrupt instead of polling every 20 ms.
- **Power and charging**: charger details are published in the standard structure, with USB PD profiles, the charger description and the battery's capacity and temperature fields (by bigshezhang); time to empty and time to full come straight from the ADSP (PR #53, by bigshezhang); the charge limit range follows Linux `qcom_battmgr` at 55–100.
- **Sleep**: system sleep is stable and wakes on time: the lid, the power key and the RTC wake it through one PDC interrupt path instead of polling; the RPMh votes of seven drivers share one cache, sleep and wake votes are sent at suspend and non-keepalive bus votes withdrawn; an idle video decoder powers down during sleep. The SoC does not reach CX power collapse yet, so standby drain is not yet at the stock level.
- **Boot and installation**: the cross-reset boot mailbox and boot counters move from memory that decays across resets to PMIC SDAM2, so one-shot requests to switch systems and the boot counters are no longer lost now and then (#35, #73, #85); the stage the current and the previous boot reached is recorded, shown by `boot-switch boot-stage` in Ubuntu. Every wait in the boot menu and loader is bounded; when the default entry fails the next bootable system starts, and with none the tablet stops in Fastboot. Starting Ubuntu from the menu no longer fails on a NULL console handle or a missing firmware vendor string (by tyxu). The installer creates an 8 MiB `macos_nvram` partition; adds `--next-boot` to start a chosen system on the first boot after installing; picks the installer's serial port by the tablet serial number on Linux hosts; and no longer fails to read or write `/dev/mem` when clearing the boot mailbox (by EnglandLobster).
- **Keyboard cover**: closing the cover releases pressed keys and stops reports (by bigshezhang); the touchpad switch survives sleep, and contacts and top-row shortcuts are no longer cleared or mapped wrongly (by bigshezhang); touchpad contacts the hardware marks as palms are ignored (PR #51, by bigshezhang).
- **USB-C peripherals**: Realtek RTL8153/8156 USB network adapters switch to native CDC-NCM (by bigshezhang); the hardware LPM that dropped USB 2.0 devices is off, and plugging is signalled by UCSI events (by bigshezhang).
- **Camera**: live preview runs at the sensor's native rate of about 30 fps instead of about 15 fps; the software ISP's sRGB conversion uses a lookup table (by bigshezhang).
- **System and apps**: the kernel enables `nullfs`, so quarantined apps downloaded with a browser open (by bigshezhang); `rapportd` no longer keeps asking for local network access (by bigshezhang); a read-only `SysCfg` is published, so Safari's web content process no longer waits 5 seconds (by EnglandLobster). Apple Account, iCloud and the App Store are still in development; this release adds some of the pieces they need (PR #17, by EnglandLobster; PRs #37, #38, #39, #40 and #77, by bigshezhang), and these services do not work yet.
- **Build and contributing**: pinned sources are fetched into a temporary directory first, so a failed fetch no longer leaves a broken checkout; local XNU patches are named by topic; the contribution guide is rewritten. Development and pull requests move to the `dev` branch, `main` only changes at a release, and installations use the latest release tag.

## 0.5.0

2026-12-06

Major release: hardware video decoding. H.264 and HEVC video now goes to the SM8750 hardware decoder by default and reaches apps through the system's VideoToolbox; Safari and Chrome 159 or later use it without per-app grants. Upgrading from 0.4.0 only updates the boot files on the ESP.

- **Hardware decoding**: the decoder is attached to VideoToolbox by default, with H.264 and HEVC Main and Main 10 up to 1080p; its output matches the software decoder's reference frame by frame. The boot argument `piano-video-vt=0` switches back to software decoding.
- **Browsers**: the system sandbox admits the decoder through the virtual-device rules that the WebKit and Chromium GPU process profiles already carry, replacing the previous allowlist by process name and code signature. The GPU process of Chrome 159 or later uses hardware decoding directly; Chrome 158 and earlier still decode in software.
- **Decoder driver**: following the Linux iris driver, accepts every sample shape VideoToolbox allows, adopts the profile and level the firmware reports, and no longer disables the decoder until reboot after a single failed session. The worker is woken by the decoder's interrupt instead of polling every millisecond, and decoded frames are written to the destination IOSurface through the kernel's physical aperture instead of a new mapping per frame.
- **Firmware**: the decoder firmware `vpu35_4v.mbn` ships in the repository and in the project image, so it no longer has to be extracted from the stock vendor image.
- **Power**: playing 1080p60 H.264 in Safari, hardware decoding draws about 0.4–0.5 A less battery current than software decoding (same tablet on a computer USB port, two alternating boots each).
- **Build**: adds a compile cache (ccache and sccache) beside the product cache, so changing one patch rebuilds in about a minute.

## 0.4.0

2026-12-05

Major release: boot and Bluetooth. Adds a unified boot menu and four standalone install layouts, moves Bluetooth to the stock system daemons with keyboard, mouse and headphone pairing, switches the touchscreen to native multi-touch with automatic on-screen keyboard show/hide, adds five built-in HiDPI scales, native auto-brightness, default Mac key positions on the keyboard cover, external USB devices and docks, low-battery protection, and fixes several system and app crashes.

- **Boot and multi-boot**: the installer supports four standalone layouts (`macos`, `android-macos`, `linux-macos`, `android-linux-macos`) so Android, Ubuntu and macOS can be installed in any combination. `boot_a` is written once at installation (after a temporary `fastboot boot` check) and carries only Stage 0 and the board UEFI drivers; the UniXNU boot menu and loader live on the ESP (`UniXNU.efi`), opened by holding a Volume key at power-on to pick an OS or enter Fastboot. Adds the cross-OS `boot-switch` tool (request the next OS from macOS or Ubuntu, and list or change the default OS from Ubuntu); Ubuntu now boots straight from `linux_rootfs` through `Ext4Dxe` so kernel upgrades no longer rewrite `boot_a`. Upgrades update only the ESP boot files, rotate `BOOT.PREV.BIN` and `UniXNU.prev.efi` for rollback, and leave `unixnu.toml` untouched. Upgrading from 0.3.0 or earlier requires a fresh installation because the `boot_a` boot layout changed (#6).
- **Bluetooth**: the driver now provides POSIX H4 transport over `/dev/cu.BLTH` with an in-kernel compatibility shim, running the stock `BlueTool` and `bluetoothd` daemons directly and dropping the userspace binary patcher and restart retry scripts; adds a system-keybag `AppleKeyStore` service so Classic link keys and BLE bonding records persist. Scanning, pairing and connecting Bluetooth keyboards, mice and headphones now work and survive restarts.
- **Touch and on-screen keyboard**: the touchscreen driver now reports through the native direct-touch HID stack instead of translating contacts into mouse motion and wheel steps, enabling scrolling with momentum, pinch zoom and multi-finger gestures with automatic rotation. Adds an event-driven agent that shows the Accessibility Keyboard when the keyboard cover is detached with no external keyboard connected and hides it when a physical keyboard returns, fixing the bug where reattaching the cover left the on-screen keyboard up (passes all four toggle arguments with the required entitlement while leaving Switch Control untouched).
- **Display**: adds five 2× Retina HiDPI scales (150%, 175%, 200% default, 225%, 250%) for the built-in 13.2-inch panel, using the DPU's four QSEED4 pipes for hardware scaling while keeping the default 200% mode on the 1:1 zero-copy scanout path and falling back to multithreaded CPU composition if hardware refuses a scaled frame (PR #3, by Jack4A). Fixes the panel dot-pitch calculation so System Settings displays all recommended scale icons; ships the display override in the project image with pre-seeded links on new Data volumes so modes are available from the first boot; `gop-shot` now captures moving frames and pre-scale source frames across all HiDPI modes instead of failing with `EBUSY` on mid-copy flips.
- **Auto-brightness**: exposes the ambient light sensor as a native HID service to CoreBrightness so the system auto-brightness toggle and learning work, removing the previous in-kernel auto-brightness loop that WindowServer's brightness updates stopped shortly after boot.
- **USB-C peripherals**: narrows the USB controller's SMMU mapping to XNU-managed memory so invalid DMA raises a bus error for the driver instead of resetting the SoC (#13); enables 5 V OTG power (up to 1250 mA) for bus-powered devices and switches to host mode for powered docks regardless of VBUS direction; adds USB storage and HID driver matching rules, fixes a cancellation race when controller hand-off times out, and mounts `pstore` in the maintenance image so the last console log remains readable after a reset.
- **Keyboard cover**: remaps the bottom-row modifiers to Mac key positions in the driver by default (Command on both sides of the space bar, Option outside it, Control at the bottom left) and turns the magnifier key into fn (F1–F12 on the top row, and Forward Delete, Home, End, Page Up and Page Down with Backspace and the arrow keys); takes effect at the login window and on existing installations while still composing with System Settings modifier remapping.
- **Power**: fixed macOS running the battery down to cut-out with no warning or sleep. Sustained net discharge on a weak power source (such as a computer USB port) at or below 10% now triggers the system low-battery warning, and reaching 2% requests emergency sleep.
- **Apps**: aligns all non-fixed 64-bit user memory placements (including Mach VM, `MAP_JIT` and random placements) and executable and dyld load slides to 16 KiB boundaries while keeping 4 KiB kernel pages, fixing startup crashes in VS Code and other Electron/Chromium apps.
- **Kernel**: handles the discover-only owner probe bit that macOS 27's `libdispatch` passes to `EVFILT_WORKLOOP`, stopping stale wakeups and premature `dispatch_sync` returns that caused `locationd` and `mds_stores` to crash repeatedly while draining serial queues.
- **Graphics**: fixed Turnip corrupting driver state on GPU memory allocation failure when growing private-memory, visibility-stream or tessellation buffers; new allocations are now committed only on success.
- **Storage**: starts the Data store window at the first block of `macos_data` so a kernel built for a different layout recognizes and preserves an existing Data store instead of overwriting its pages.
- **Build and debugging**: adds a shared content-addressed product cache with per-component input keys and verifies pinned checkouts, toolchains and SDKs before reuse; fixes the development debug serial shell stalling on exact 512-byte packets and full PTY queues; expands `erhai-bench` with display mode switching and frame-trace, wakeup, memory-bandwidth and storage measurement subcommands.

## 0.3.0

2026-12-05

Major release: the cover's trackpad goes through the native trackpad driver, the stock charger starts fast charging soon after it is plugged in, and the on-screen keyboard works on the lock screen and in the login window.

- **Keyboard cover**: the trackpad is now handled by the system's native trackpad driver: scrolling with momentum, smooth zoom and three- and four-finger gestures that follow the fingers, adjustable in System Settings → Trackpad. The driver used to turn contacts into mouse motion and scroll-wheel steps (PR #16, by EnglandLobster).
- **Charging**: fast charging starts soon after the stock SUPERVOOC charger is plugged in. It used to charge at about 10 W for about a minute first: the adapter's first ask at the end of the handshake came before we were ready and was declined, and the pause before it asked again was taken for a lost connection, so the handshake restarted four times before falling back. As in the vendor driver, a declined ask now stops the frame timeout.
- **Camera**: the front and rear cameras no longer swap red and blue (red objects looked blue). Both sensors read out in BGGR order when not flipped; they were treated as RGGB (#9, PR #11, by bigshezhang).
- **System**: updating from an earlier version no longer resets a computer name the user changed (#10, PR #12, by bigshezhang).
- **Build**: extracting the Apple SDK on Linux no longer writes placeholder bytes for files hard-linked across directories in the archive; thousands of headers were damaged and `gop-shot` failed to compile (PR #14, by wuyi-levard).
- **Touch**: the on-screen keyboard (Accessibility Keyboard) now shows after login, on the lock screen and at the login window, so text and passwords can be entered without a physical keyboard. Only its switch had been turned on: the entry that selects which panel to show was missing, so its process ran and no keyboard appeared, and the login window had it off. On an installed tablet, turn Accessibility Keyboard off and on once in System Settings → Accessibility → Keyboard; for the login window as well, select it in the accessibility options of System Settings → Lock Screen.

## 0.2.2

2026-12-04

A fix release: with dual boot, the Ubuntu kernel upgrades to v1.0.2 again.

- **Dual boot**: Ubuntu kernels from v1.0.2 install again. The v1.0.2 kernel grew by about 15 MiB, the composed entry outgrew the 96 MiB of `boot_a`, and `erhai-kernel` 1.0.2 was left unconfigured; Ubuntu failed safely as designed, with `boot_a` and the switch archive untouched (OnePlus Linux issue #38). The entry now carries the kernel gzip-compressed and the bootloader inflates it, leaving about 42 MiB with v1.0.2. The composer lives in Ubuntu and does not update through APT: on a tablet with dual boot, run `sudo boot/select/launcher/install /usr/lib/erhai/coexist/macos-entry.bin` once more in Ubuntu from this release's repository (the entry file is unchanged, so the installed one will do), then `sudo dpkg --configure -a` to finish the stuck kernel package. When you update macOS with `tools/install update`, the installer points to this step too.

## 0.2.1

2026-12-04

A fix release: System Settings and other apps no longer quit while scrolling smoothly, a regression in 0.2.0.

- **System**: fixed a regression in 0.2.0: System Settings and other apps quit while scrolling smoothly. 0.2.0 removed the work-interval privilege that every process had been given, while open-source XNU checks that privilege on every work interval it creates; work intervals now follow the macOS rules, so an app's CA_CLIENT interval and grouped audio or default intervals need no privilege, and every other type still does (PR #7, by EnglandLobster).
- **System**: a work interval releases its thread group when it is freed. These thread groups were never released before, so every app left at least one behind (PR #7).

## 0.2.0

2026-12-04

A major release for charging. The stock SUPERVOOC charger charges directly through the two charge pumps, PD and QC chargers are raised to 9 V, and the system manages charging by the cell temperature. It also fixes external USB devices, library loading in third-party apps and the off-colour lock screen, and supports the Apple Magic Mouse.

- **Display**: fixed the lock screen flickering after wake with some frames in red/blue-swapped colours, and the off-colour patches left on the desktop. Turnip read linear BGRA framebuffers back from GPU tile memory without resetting the channel order.
- **USB-C**: fixed the controller's interrupt never arriving in host mode. Apple's xHCI driver unregisters and registers its interrupt again within one session, and every enable after that was refused, so no event was handled and external devices could not enumerate. A host session now uses the controller's hardware interrupt (#1).
- **Apps**: fixed ad-hoc signed apps failing to load their own or third-party libraries, frameworks and plug-ins (Electron, Python extensions, Node.js native modules), and programs with the `com.apple.security.cs.disable-library-validation` entitlement failing the same way (#4). The kernel configuration kept the iOS code-signing options, which force library validation on every process; the code-signing and security options now match macOS.
- **Charging**: charging is now one model: a path is chosen by the kind of charger, a path that fails falls back to the next one, and the system decides when the battery is full, when to recharge, and the charge voltage and current for the cell temperature.
  - The stock SUPERVOOC charger now charges directly through the tablet's two charge pumps; USB PD chargers with PPS charge through the pumps too, at the current the charger grants, up to 5 A; QC chargers are raised to 9 V.
  - USB PD chargers actually stayed at 5 V: the charger firmware reports a PD charger sitting at 5 V as a computer's USB port, so the driver never asked for 9 V (#2). The source is now identified from the adapter type property and the Type-C contract.
  - New cell supervision: charging stops when the battery is full and resumes when the voltage falls back; the charge voltage follows temperature bands, the charge current is limited when cold, and charging stops on cell over-voltage. None of this was done before; only the firmware's defaults applied.
  - A charge the firmware's own charge timer ended is started again automatically.
  - While a charger is connected (other than a computer's USB port) and the battery is not full, the system does not sleep.
  - The 80% limit of the `erhai-charge-limit=80` boot argument applies to every power source.
- **Dual boot**: Ubuntu on the tablet now composes the coexistence entry, and composes it again with the new kernel at every Ubuntu kernel upgrade; `erhai-kernel` is no longer held at its current version. Ubuntu kernel v1.0.1 or later is required.
  - The bundle carries the macOS entry file `macos-entry.bin`; one command in the tablet's Ubuntu installs the entry and the "Restart to macOS" menu item, and releases the hold earlier versions set.
  - With dual boot, `install update` updates only the ESP and no longer writes `boot_a`; when the macOS half of the entry in `boot_a` differs from the new bundle's, it ends by asking to reinstall the entry in Ubuntu with the new entry file.
- **Build**: no Linux kernel is compiled. The RAM installer uses the kernel of the OnePlus Ubuntu v1.0.1 release, and the macOS boot images take their ABL device tree from the same release.
- **Bluetooth**: a paired Apple Magic Mouse works. The kernel collection did not keep its driver `AppleBluetoothMultitouch`, so the mouse connected but produced no input (PR #5, by linux0922).
- **Build**: a rebuild reuses the system volume's file inventory, checks each Apple input file once and no longer redoes unchanged steps.
- **Contributing**: a contribution standard and the self-check script `tools/pr-check`; continuous integration runs the same checks on pull requests.

## 0.1.2

2026-12-02

A fix release: the clock without a network, NVRAM settings kept across restarts, the Wi‑Fi country code from the region and a larger scan list, each tablet's own identity and name, TRIM on the Data volume, and absorbed upstream fixes.

- **Graphics**: four Metal frontend improvements from lenzhang's 8 Pro project: WindowServer's encoding thread runs at its compositor thread's priority with fewer wake-ups; Chrome and other browsers get GPU WebGL and WebGPU; kernels Core Image compiles at run time get their function reflection and keep the caller's compiler arguments.
- **Installation**: one bundle installs on several tablets. The hardware UUID (from which the Bluetooth address follows) and the Wi‑Fi address are no longer fixed at build time: the installer generates them at random for each tablet, writes them to the ESP, and they go into the device tree at startup. Tablets installed from one bundle used to share these values, and every tablet had the same Wi‑Fi address. An installed tablet gets its identity at the next upgrade; its hardware UUID and Bluetooth and Wi‑Fi addresses change then, and Bluetooth devices have to be paired again.
- **Security**: the kernel's random seed at startup differs on every boot. It used to be generated at build time and was the same on every boot of a boot payload.
- **Clock**: a startup without a network no longer starts in 1970. When the system sets the time, the offset goes into the power management chip's real-time clock (where Linux keeps it too), and the next startup, of macOS or Linux, begins from that time. While the real-time clock has no offset yet, the later of the build time and the last time before shutdown is the starting point, on every startup.
- **Settings**: settings macOS writes to NVRAM while it runs survive a restart. The tablet has no NVRAM storage, and they used to be lost. Variables the system writes again at every startup (the display brightness, for example) are not kept this way.
- **Wi‑Fi**: the country code follows the system region (CN for Simplified Chinese) instead of the firmware's default, US, and a change of country the system asks for reaches the firmware. The scan list holds up to 128 networks instead of 32; when it is full the strongest stay, and the network in use always stays.
- **Network**: each tablet has its own computer name, "OnePlus Pad 2 Pro (XXXX)", and local host name, with XXXX from its Wi‑Fi address. All tablets used to have the same name on the network.
- **Storage**: Data blocks APFS frees are unmapped (TRIM) on the UFS device, only within macOS's Data partition; not enabled when the storage device does not support it, and the boot argument `data-store-unmap=0` turns it off.
- **Memory**: with hardware video decoding off (the default), 256 MiB of memory is no longer taken at startup.
- **Restart and shutdown**: a restart or shutdown stuck for more than 120 seconds is completed by the system itself, without a long press of the power key.
- **Wi‑Fi**: a quick off and on no longer loses the off acknowledgement; the join helper accepts receipts only for the current association and tries once more when the join at startup did not succeed (upstream fixes).
- **Lid**: opening the keyboard cover tells the system first, so the tablet no longer goes back to sleep right after it is opened (upstream fix).
- **Thermal**: an invalid temperature sample is read again and taken the way Linux takes it; 5–9 % of the samples used to miss a sensor, and a sensor that stayed invalid counted as cool.
- **USB debugging**: the device controller recovers by itself with a soft reset when it wedges, and reconnects to the computer (upstream fix).
- **Installation**: when upgrading an installed tablet, the installer can write a second file to the ESP in the same session (for example the tablet's identity); the RAM installer lacked `mountpoint`, so the ESP stayed mounted and the second mount failed.
- **Build**: rebuilding on an existing output now recompiles the Metal plugin, Turnip and the graphics bundle when their inputs change. They used to be reused whenever the old files were present, so 0.1.1 built on a 0.1.0 output kept the old Turnip and missed the 0.1.1 GPU memory cache budget fix. If you built that way, run `tools/build bundle` once more with the current version; builds in a fresh output are not affected.
- **Build**: the few files and the XNU patches taken from community sources (Droid-VM, veil, lenzhang, UniXNU, DarwinBoot, Project-SunUEFI, UniXNU-erhai) ship with the repository instead of being downloaded one by one; their origins and licences are listed in `NOTICE`. The build products are unchanged.
- **Build**: the optional path that re-extracted stock firmware from a full OTA package is gone; the stock files ship with the repository.
- **Build**: the RAM installer is now the same on every build.
- **Documentation**: the home page and the FAQ state which tablets are supported: 512 GB storage with 12 GB or 16 GB of memory.

## 0.1.1

2026-12-01

A fix release for the problems found in daily use on the night 0.1.0 was published.

- **Touch**: the touchscreen did not respond after a fresh installation. The touch firmware was never part of the build; it is now bundled and installed.
- **Graphics**: the screen flickered with many apps open, and apps such as Freeform and Weather crashed. The GPU driver now uses upstream's paged GPU memory, so the mapping table and the number of connections no longer hit fixed limits; under the same load, refused GPU connections went from 9 processes per run to none. Chrome recognises the GPU.
- **Chrome and other third-party apps**: they crashed with a pointer authentication failure when throwing an exception. arm64 apps now run with all user pointer authentication keys off, as on Apple hardware.
- **System Settings**: panes that need an administrator to unlock them (Date & Time, for example) rejected the correct password. Credential checks now run in Apple's AppleCredentialManager in its software mode.
- **System services**: usermanagerd crashed at boot. The persistent Data volume is no longer marked as ephemeral storage.
- **Storage**: the disks report as internal solid-state drives.
- **Defaults**: a fresh installation presets the time zone from the system language (Shanghai for Simplified Chinese) and no longer downloads macOS updates it cannot install.
- **Build and upgrade**: `tools/build bundle --development` opens the USB debug channel (off by default); `tools/install update` can be run repeatedly with the same work directory; changing a kernel patch no longer requires a fresh build directory.

## 0.1.0 (preview)

2026-11-30

The first preview that can be installed and used day to day. Some features are still in development, and it is not yet recommended as your main system; read the [disclaimer](UPSTREAM-README.md#disclaimer) before use.

### What it can do

- **Installation**: install with one command on a computer, macOS alone or as a dual-boot setup with Linux. Before writing, the installer backs up the partition table and boot partitions to the computer, so Android can be restored if something goes wrong.
- **Upgrades**: only the boot payload is replaced; the system volume and your files and settings in Data stay untouched.
- **System**: macOS 27.3 developer beta, booting straight to the desktop in Simplified Chinese by default, with Pinyin input. The system files are downloaded from Apple's servers at build time.
- **Performance**: all eight CPU cores on, single-threaded about 104% and multi-threaded about 98% of Linux on the same tablet; Adreno 830 hardware graphics acceleration, 120 Hz screen.
- **Touch and input**: touchscreen, active pen (pressure, tilt), keyboard cover (keyboard, touchpad and gestures), USB keyboards and mice.
- **Display**: auto-brightness, auto-rotation, screen off when the keyboard cover closes.
- **Connectivity**: Wi‑Fi, Bluetooth, USB-C peripherals.
- **Sound**: six speakers, two microphones.
- **Power**: battery level, USB PD 9 V fast charging, sleep and wake.
- **Cameras**: front and rear photos (dedicated app), torch.

### Known issues

- Hardware video decoding is off by default; video and the aerial lock-screen wallpaper are decoded in software and use a lot of power.
- External displays do not work yet.
- Bluetooth peripherals cannot be paired yet.
- The original 67 W fast charging and deep standby are not supported yet.
- Apple Account, iCloud, the App Store, online system updates, FileVault and x86 apps are not available.
- The installer supports only the 512 GB model.
- With dual boot, Ubuntu's kernel package is held at its current version.

Details for each item are in the [status on the front page](UPSTREAM-README.md).
