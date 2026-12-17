<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
# Changelog

[中文](CHANGELOG.md)

## 0.12.2

2026-12-18

This is a performance and heat release: desktop composition takes half the GPU time, so web scrolling and Mission Control are visibly smoother; background work no longer runs on the two Prime cores, so CPU temperature and system power drop clearly when idle and under background load. You can upgrade directly from `0.8.2`, `0.9.x`, `0.10.x`, `0.11.x` or `0.12.x` with `tools/install update`.

- **Faster desktop composition** (#323, #331): every composition pass of WindowServer carries a temporary (memoryless) colour attachment it almost never uses. The Metal translator cleared it at the start of each pass, so the GPU driver treated the 3392×2400 full-screen composition as a tiled pass and moved about 62 MiB between on-chip memory and DRAM in each one. Such an attachment that nothing reads or writes is now neither bound nor cleared; it is brought in, starting from 0, only when a draw uses it, as on a Mac. On the same tablet (3 rounds each): web scrolling 60 → 86 fps with frames longer than two refreshes 47% → 24%; the Mission Control animation 29 → 40 fps with 10.9 → 5.6 ms of GPU time a frame; 2.2 → 0.9 ms of GPU time a frame while dragging a window. Thanks to @lcy0108 (#331) for the implementation, and @treant5612 and @chinghoi for the diagnosis and measurements.
- **Background work off the Prime cores**: with no Apple performance controller, utility and background priority work went to the two 4.32 GHz Prime cores first, where the firmware's energy model prices the same work 25–70% higher. It now stays on the six-core cluster as on a Mac, and foreground apps are unaffected; as on a Mac, command-line programs started through system services such as SSH are treated the same way. On the same tablet, eight busy threads ran at 68 °C instead of 102 °C on the hottest core and 9.0 W instead of 16.0 W system power, for 26% less throughput; idle after that load, 38 °C instead of 47 °C and 4.6 W instead of 5.7 W.
- **Input boost at 2.4 GHz**: every touch, pen, keyboard and trackpad report raises both CPU clusters for 200 ms, so a whole gesture ran at 3.07 / 3.80 GHz. The boost now goes to 2.4 GHz and the governor still raises the clock where demand needs it; window dragging and scrolling keep their frame rates, and the median from an injected touch to the screen went from 12.5 to 7.5 ms.
- **Kernel log**: the video driver no longer logs every SMMU store and TLB sync (about 4,800 lines in a regression run), so diagnostic lines such as the touch firmware reload are no longer pushed out of the kernel message buffer.

## 0.12.1

2026-12-17

This is a fix release: it fixes PerfPowerServices keeping one processor core busy on 0.12.0, which warmed the tablet even when idle (#325), and brings a batch of community fixes: the touchpad of the detached keyboard, enterprise Wi‑Fi authentication, a Metal rendering hang, the compositor's frame wait, a misplaced status menu popover, and the installer's backup on exFAT. You can upgrade directly from `0.8.2`, `0.9.x`, `0.10.x`, `0.11.x` or `0.12.0` with `tools/install update`.

- **A background process keeping a core busy** (#325): PerfPowerServices, running again since 0.12.0, enumerates the SMC keys when it starts. The tablet's AppleSMC endpoint accepted only `powerd`'s client type and refused the connection PerfPowerServices makes through `libSMC`; its enumeration loop ends only when the SMC reports no more keys, so after the failed connection it spun, using about one core. The endpoint now serves it with the Mac's class name, client type and request format, so the enumeration ends at once; the entitlement requirements are unchanged. On the same idle tablet, PerfPowerServices went from 59.7 s of CPU time per 60 s to 0. Thanks to @bloom2017 for the report and @wuyi-levard for the diagnosis and fix.
- **Touchpad of the detached keyboard** (#287): when the official magnetic keyboard is detached and connects over Bluetooth, its touchpad works as a native trackpad, with multi-finger gestures and press-to-click; the keys and the Caps Lock light work as before. Thanks to @jimdeng1221.
- **Enterprise Wi‑Fi**: some access points send their only EAP request about 10 ms after association, before the system's authentication process listens; it was dropped and authentication stalled. That frame is now kept until the authentication process listens. Thanks to @FAYER-0610.
- **Metal rendering hang**: a render encoder waiting for room in the command queue was not woken when another thread emptied the queue, so the app hung. Thanks to @minjeg.
- **Compositor frame wait**: the GPU progress a frame waits for is recorded when the frame is submitted, not when the hardware is programmed, where it could pick up the next frame's; single frames no longer wait a frame or more longer (up to 72 ms in the report). Thanks to @wuyi-levard.
- **Status menu popover** (#319): choosing an option in the custom display panel no longer shifts the content or cuts off the bottom buttons. Thanks to @wuyi-levard.
- **Installer** (#322): backing up the stock Android images no longer fails when the `--work` directory is on exFAT or another file system without hard links. Thanks to @yang904529242-bit.

### Upgrade

- If you upgraded from `0.11.x`, or turned PerfPowerServices off because of #325, turn it on once after upgrading and restart, so the battery usage history has data:

  ```sh
  sudo launchctl enable system/com.apple.PerfPowerServices
  sudo launchctl enable system/com.apple.PerfPowerServicesExtended
  ```

## 0.12.0

2026-12-16

This is a feature release focused on hardware video decoding and desktop stability: sandboxed apps such as browsers can use hardware decoding, and several videos can be decoded in hardware at once. It fixes the desktop dropping to the login window with many apps open (#310) and Wi‑Fi downloads almost stalling while the system has AWDL on, and adds enterprise Wi‑Fi, the battery charge limit and Lock Rotation in the status menu. You can upgrade directly from `0.8.2`, `0.9.x`, `0.10.x` or `0.11.x` with `tools/install update`.

- **Hardware decoding in sandboxed apps**: the decoder processes of Chrome and Firefox, and sandboxed App Store apps, cannot open the video processor themselves; on a Mac they use the hardware through the system's decode service (VTDecoderXPCService). The tablet now works the same way: the project ships a decoder plug-in in the system's video plug-in folder, so sandboxed apps decode H.264, HEVC, VP9 and AV1 in hardware, frame for frame identical to decoding inside the app's own process.
- **Several decodes at once** (#315): the video processor used to serve a single decode for the whole system, so a second video (Safari while the aerial wallpaper plays, for example) failed. Now up to 16 sessions share it, admitted within a total frame-size and frame-rate budget as in the Linux iris driver; over budget, the system falls back to software decoding. The clock is the lowest of seven levels that covers the load of all sessions. VP9 is limited to the stock rating: 4096 wide, 6 sessions.
- **Video compatibility**: every parameter set in an `avcC`/`hvcC` record goes to the decoder; H.264 POC type 1 and HEVC default display windows are accepted; one app can hold several encoding sessions; 4:2:2 and 4:4:4 video is refused when the session is created, so the system falls back to software decoding.
- **Desktop dropping to the login window with many apps open** (#310): WindowServer imports every app's window contents into its own GPU address space, which was only 3.5 GiB. With many apps open, or after playing high-resolution video, it became fragmented, a full-screen composite texture could not be allocated, and WindowServer aborted on an assertion, ending the login session. The GPU address space is now as large as the hardware allows, 512 GiB: 63.5 GiB for WindowServer and 7 GiB for each app (was 4 GiB), with the per-object limit raised from 1 GiB to about 4 GiB; only the command buffers that the hardware requires to stay within a 4 GiB boundary are kept within one. Small allocations are also kept at the top of the address space, and a failed allocation frees idle GPU memory and tries once more. Thanks to @snwct for tracking it down (#307, #308).
- **Slow Wi‑Fi while AWDL is on** (#306): while the system had AWDL on (for AirDrop, Handoff and the like), every frame after the first in a router's aggregated frame was dropped, and downloads could fall below 1 Mbps. Each subframe now takes the address information of the first one in its aggregate. Thanks to @snwct.
- **Enterprise Wi‑Fi** (#305): WPA2/WPA3 enterprise networks (802.1X) are supported, with authentication done by the system's own `eapolclient`. Not yet tested on an enterprise network; feedback in #219 is welcome. Thanks to @snwct.
- **Battery charge limit** (#304): the charge limit in System Settings → Battery takes effect: at the limit charging stops and the power adapter keeps powering the tablet, with every charging protection still in force. Thanks to @wuyi-levard.
- **Typing on the detached official keyboard** (#287): the keyboard's HID report map over Bluetooth is 567 bytes, over ATT's 512-byte attribute limit, and the system read only the first 516 bytes. With the Bluetooth GATT MTU at 512 the whole map is read, and the detached keyboard types; its trackpad is not supported yet. Thanks to @snwct for the suggestion and @jimdeng1221 for the measurements.
- **Game graphics** (#317): Metal's `presentDrawable:afterMinimumDuration:` and store actions set late are now implemented, fixing the 3D scenes of Unity games run through PlayCover; a Metal method the frontend does not implement yet is logged once, to make such gaps easy to find. Thanks to @minjeg.
- **Scheduling**: the thread groups of WindowServer's compositing are marked UI-critical, and three scoring defects in the clutch scheduler are fixed, so foreground animation is pushed aside less by background work when the CPU is busy. The idea comes from Snapdragon-Hackintosh.
- **Lock Rotation**: the status menu's More Options has Lock Rotation.
- **On-screen keyboard** (#226): with no keyboard attached, the on-screen keyboard comes back after it is closed, so a password can always be typed.
- **Battery usage history**: PerfPowerServices runs again, so the usage history in Battery settings has data again.
- **Install and upgrade** (#273, #309, #318): the parked installer carries the stock boot image's OS version and security patch level, so base firmware such as ColorOS 15 no longer refuses the trial boot; `tools/build bundle --update-only` packages only the boot components an upgrade uses, and an upgrade checks only the files it writes. Thanks to @bluesky2637, @kevin808 and @yang904529242-bit.
- **Diagnosing restarts**: when a processor core stops taking interrupts, the kernel records what it was doing, readable after the restart; the FAQ has two new entries, "The tablet restarted by itself" and "The desktop suddenly returns to the login window", on what to collect.
- **Measuring tools**: memory bandwidth, GPU and frame pacing tools imported from Snapdragon-Hackintosh; `erhai-bench trace analyze` no longer misses the GPU time of DisplayHold frames (#314). Thanks to @lcy0108 for the report.

### Upgrade

- After upgrading from `0.11.x`, turn the battery usage history on once and restart:

  ```sh
  sudo launchctl enable system/com.apple.PerfPowerServices
  sudo launchctl enable system/com.apple.PerfPowerServicesExtended
  ```

## 0.11.1

2026-12-16

This is a fix release. It fixes App Store and other apps stalling for tens of seconds after opening and system background services restarting over and over, fixes accounts created in Users & Groups that could not log in (#272) and occasional crashes of apps such as Ghostty (#271), and brings in a batch of community GPU, video and memory improvements. You can upgrade from `0.8.2`, `0.9.x`, `0.10.x` or `0.11.0` directly with `tools/install update`.

- **Stalling apps and background services that keep restarting**: system services this tablet cannot run (the activation service `mobileactivationd`, `prngseedd`, which reseeds randomness from the Secure Enclave, and others) had their execution denied by the kernel, but launchd kept them registered and retried every 10 s, so programs calling them waited. App Store asks the activation service for a device certificate through FairPlay when it plays its front-page video, and its main thread stalled for about 55 s. These services are now disabled in launchd and their callers get an error at once; an upgraded system disables them at boot too. On the same tablet the activation service used to fail to start 68 times in the first 10 minutes and App Store stalled for 55 s; with this release there are no such start failures and App Store responds normally.
- **XProtect and endpoint security processes** (#168): the EndpointSecurity kernel extension that `xprotectd` and `endpointsecurityd` need does not match this project's kernel security policy interface, and the two restarted every 10 s; they are no longer loaded. XProtect is not available yet; see Known issues.
- **AirDrop**: a system upgraded from an earlier release now writes the Bluetooth setting AirDrop needs at boot, so no manual command is needed.
- **Logging in to new accounts** (#272, #294): the kernel keybag gains the SecureToken interfaces, so accounts created in Users & Groups can log in after a restart. Thanks to @snwct.
- **Occasional app crashes** (#271): the graphics plugin no longer changes environment variables while an app runs, fixing occasional crashes when opening apps such as Ghostty. Thanks to @Ethan13322836698 for the report and @nadelacruz-00 for pinpointing it.
- **The right lock state for system services**: system services without a login session (CoreDuet, Biome, background task scheduling and others) were always told the device was locked and could not reach protected data; they now get the real state.
- **Real-time audio threads and system interfaces**: the kernel gains the start, update and finish operations of work intervals (real-time audio thread groups) and the persona lookup by audit token, which Apple's open-source kernel leaves out.
- **GPU, video and memory** (#298, #299): fixes an interrupt storm after the GPU sleeps; the Metal memory pool reclaims preallocated and idle blocks (the author measured about 1.3–1.6 GiB less wired memory); the GPU wake boost no longer doubles to the top frequency on idle repaints; 4:2:0 video textures are read in place in every process, so VideoToolbox no longer falls back to the CPU. Thanks to @snwct and @wuyi-levard.
- **Building on a Mac** (#300, #302): groundwork for assembling the system disk on an Apple Silicon Mac. Thanks to @yang904529242-bit.

## 0.11.0

2026-12-15

This is a feature release: AirDrop to and from Macs and iPhones, WPA3 networks, the front camera as a system camera and charging for an attached stylus. Wi‑Fi download throughput rises by about 40% in the author's test, swap moves to macOS's encrypted swap and compressor sizing, video encoding and decoding gets a batch of compatibility fixes, and three processor features are turned on. You can upgrade from `0.8.2`, `0.9.x` or `0.10.x` directly with `tools/install update`.

- **AirDrop** (#267, #268): Bluetooth gains BT 5.0 extended advertising and scanning, and Wi‑Fi gains the `awdl0` peer-to-peer interface, so the system's own AirDrop finds nearby Macs and iPhones, authenticates with a 6-digit code and sends and receives files both ways. When AirDrop is not in use, the Wi‑Fi data path and operating mode are as before. On the same tablet with and without it, large Wi‑Fi downloads (rate and checksum), rejoining about 9 s after Wi‑Fi is turned off and on, and the Classic, Low Energy and mouse Bluetooth regression checks are unchanged. Thanks to @snwct.
- **WPA3 and protected management frames** (#249, #250): WPA3-SAE (with H2E), 802.11w protected management frames, BIP-CMAC-128 and PSK-SHA256, so networks that allow only WPA3 or require management frame protection can be joined. Thanks to @snwct.
- **Wi‑Fi throughput** (#243, #244): Wi‑Fi DMA uses the hardware-coherent cached mapping, receive and transmit work in batches, TCP and UDP checksum offload is on for IPv4 and IPv6, and received A‑MSDU aggregates are accepted; the interface reports the real link rate instead of a fixed 150 Mbps. In the author's test, downloading from a gigabit wired host over 5 GHz HE80, a single stream rises from 650 Mbps to 919 Mbps (+41%). Group-addressed subframes inside an A‑MSDU are kept, as Linux does. Thanks to @snwct.
- **The front camera is a system camera** (#265): it reaches the system through CoreMediaIO, so FaceTime, Photo Booth, browsers and other apps can use it; anti-banding is supported, and reopening after standby no longer reconfigures the clocks wrongly. Thanks to @snwct.
- **Stylus charging** (#218): a stylus attached to the tablet is charged by its wireless charging chip. The stock driver's policy of cutting power 120 minutes after attach is dropped, and charging no longer stops when the stylus reports its battery level: the stylus's own charger ends the charge when full, while the chip's overcurrent, overvoltage, foreign-object and overtemperature protections still apply. Thanks to @snwct.
- **Memory and swap** (#286): the kernel uses macOS's virtual memory configuration, swap is encrypted with hardware AES, the swap file limit is back from 5 to 100, and the compressor pool is sized from the kernel address space, from 6 GiB to 9.2 GiB on a 16 GB tablet. Thanks to @snwct.
- **Video encoding and decoding** (#283): HEVC `hvcC` temporal metadata, Main Still Picture and SAR=0 are accepted; full-range `420f`/`xf20` decoding is supported; AV1 tile group parsing, VP9 hidden-frame detection, reassembly of large fragmented 4K/8K frames, a VideoToolbox deadlock on errors, padded encoder surfaces and DCI 4K are fixed; the video processor picks its clock by load and gains a 630 MHz level for 8K-class pictures. In the author's test, 1080p H.264 encoding rises from 176 fps to 319 fps. Thanks to @snwct.
- **Processor features** (#284): user threads start with speculative store bypass allowed (SSBS), the same default as Linux: a store-then-load heavy test falls from 57–58 ms to 7.4–7.7 ms (6.9 ms under Ubuntu on the same tablet, three runs each). The system reports the AES, PMULL, SHA1 and SHA256 instructions truthfully (`hw.optional.arm.FEAT_*` and the commpage), so third-party programs that pick their implementation from these flags can use hardware cryptography; the system's own CommonCrypto throughput is unchanged. Normal memory and translation table walks become Inner Shareable; medians of five runs on the same tablet: 256 MiB random loads fall from 125.5 ns to 117.7 ns (180 ns under Ubuntu) and a core-to-core round trip from 67.6 ns to 61.3 ns (92 ns under Ubuntu). Thanks to @wuyi-levard for the tuning roadmap.
- **Status bar and installer** (#275, #290, #291): the status bar updates its layer contents directly, so WindowServer no longer logs about 1.5 invalid-window errors a second; `tools/install update` checks the installed system and boot layout before previewing an update. Thanks to @wuyi-levard and @kevin808.
- **System logs** (#277, #278): the kernel returns `host_statistics64` with macOS 27.3's newer structure size, and the battery node gains its battery bank child, ending the kernel log flood and powerd's error every 250 ms. Thanks to @wuyi-levard for the reports.

## 0.10.3

2026-12-15

This is a fix release. It removes, at the root, the flicker, misplaced redraws and frame drops of windows and the Dock while the pointer moves (#263), and fixes open (password-less) Wi‑Fi networks disconnecting over and over (#261). You can upgrade from `0.8.2`, `0.9.x` or `0.10.x` directly with `tools/install update`.

- **Flicker, misplaced redraws and stutter while the pointer moves** (#263): since 0.10.0 the display controller overlays the pointer on its own plane, so every pointer move is a separate presentation. The display driver handled one presentation per refresh, so pointer moves and window frames competed for the same refreshes; the system framework also queues pointer presentations first, so window frames piled up and dropped. Queued window frames were also reported complete early: their buffers went back to the system to be redrawn and were shown afterwards, which caused the flicker and misplaced redraws. Each refresh now shows every ready presentation merged into one, and a presentation completes only once its own picture is on the panel. On the same tablet, moving and redrawing a window while the pointer sweeps across the center seam and changes shape, 0.10.2 (three rounds) against this release (six rounds over two boots): the window's frames on the panel rise from 16–36 to 82–104 a second, the longest wait from submission to the panel falls from 3.0–4.0 s to under 0.16 s, buffers handed back before being shown fall from 75–198 a round to none, with no display underruns. The non-blocking pointer path added in 0.10.2 is removed. The release regression now fails when a buffer is handed back before it is shown or the window drops below 60 frames a second in this test.
- **Open Wi‑Fi** (#261, #262): joining a network without a password no longer waits for a WPA2 four-way handshake that never comes, fixing the disconnect about 10 s after association and the reconnect loop every 13 s or so.

Thanks to @wuyi-levard (#263, #269, who traced the queue order and the early completions), @jimdeng1221, @weijia99, @bboyban and @WanYin1 (#263 retests) and @XFFHT (#261, #262) for their reports, analysis and code.

## 0.10.2

2026-12-15

This release fixes green-tinted cursors, screen corruption and frame drops when moving the hardware pointer, and delivers major improvements to touch responsiveness, memory compression/swap and idle power efficiency. Settled touch latency drops from 26.4 ms to 6.1 ms (-77%), idle system load drops from 5.80 W to 4.88 W, and macOS memory compression with encrypted disk swap is now active to smooth out multi-tab workloads. Upgrade from `0.8.2`, `0.9.x`, `0.10.0` or `0.10.1` with `tools/install update`.

- **Hardware cursor color, corruption and smoothness fix** (#263, superseding #269): fixes local register-offset shadowing in the DPU cursor plane that left pixel unpack and op-mode misconfigured (causing green tint and corruption), switches both hardware stage-6 blending and the CPU fallback to straight-alpha coverage blending matching macOS's unpremultiplied cursor surfaces, expands the cursor SMMU mapping pool from 2 slots to 16, adds a non-blocking fast path for pure cursor moves, and raises the hardware cursor limit to 512×512. Verified on hardware with bit-exact display-controller MISR checks across the left pipe, right pipe and center seam plus real framebuffer inspection; continuous multi-shape cursor sweeps run at 120.7 fps with zero underruns and zero fallback copies. Thanks to @wuyi-levard for the report and analysis.
- **Touch and GPU responsiveness**: pre-wakes the GPU directly on touch and keyboard-cover input with a 150 ms boost and extends GPU slumber timeout from 100 ms to 4000 ms to avoid mid-interaction rail collapse. On the same tablet against `0.10.1`, empty-desktop `erhai-bench touchlat 8` median latency drops from 26.43 ms to 6.14 ms (-76.8%) and median submit latency drops from 16.44 ms to 4.66 ms (-71.6%); post-wake touch inject measures 3.25 ms median; standard 120 Hz desktop animation rises from 93.0 fps to 99.1 fps (110.4 fps empty desktop, 101.5 fps with Chrome open).
- **Asymmetric CPU DVFS and per-domain input boost**: replaces symmetric 45 µs DVFS rate limiting with asymmetric 500 µs ramp-up / 5 ms ramp-down and per-domain 200 ms input boost (3072 MHz performance / 3801.6 MHz prime). SCMI DVFS writes during `touchlat 8` drop from 16,515 to 826 (-95.0%); settled idle system load drops from 5.80 W to 4.88 W (-15.8%, 36.6 °C hottest); `erhai-bench cpu 3` holds full peak throughput at 470.8 median / 473.4 peak single-thread (Ubuntu 451.5) and 3214.1 eight-thread (Ubuntu 3250.5) at 88.4 °C with zero throttling.
- **Memory compression and encrypted disk swap**: enables `vm_compressor=4` and restores macOS 4 KiB pageout balance. Under a live multi-app desktop the compressor and swap subsystem operate cleanly (176k compressions, 48k decompressions, 49k pageouts), eliminating the zero-compression stall and memory-exception reporting overhead seen in `0.10.1`.
- **arm64 XNU micro-architecture and VM hotpath tuning**: reports true cache sizes via `FEAT_CCIDX` (`hw.l1icachesize` 128 KiB, `hw.l1dcachesize` 64 KiB, `hw.l2cachesize` 12 MiB), uses local TLB invalidation on cpuidle wake, skips redundant PIPT I-cache and non-coherent DMA flushes, batches `pmap_remove_options` up to 128 leaves, and rate-limits `host_statistics64` counter scans.
- **Bluetooth diagnostics and regression hardening**: publishes LE event-mask rewrite and ready-synthesis counters in `Sm8750Bluetooth` IORegistry and adds `--unpair` and `--power` to `erhai-bt-probe`; verified on hardware across BLE GATT (MTU 517), Classic BR/EDR pairing/connect, post-sleep BLE-only HOGP mouse input, and controller power cycling.

## 0.10.1

2026-12-14

This is a fix release that keeps fast charging running after pressing the power key or closing the keyboard cover while plugged in, and merges community fixes across stylus input, Bluetooth pairing, the on-screen keyboard, Metal graphics, display color matrices, Wi‑Fi and the state reporter. Upgrade from `0.8.2`, `0.9.x` or `0.10.0` with `tools/install update`.

- **Charging with the screen off or cover closed** (#257): fixes chargers dropping to 0 W after a short power-key press or closing the keyboard cover while plugged in. The charge pump driver now joins the system power tree so it suspends only for real deep sleep and hands charging back cleanly to the main charger path, rather than stopping during dark wake. Thanks to @Rain2877 for the report.
- **Stylus writing and on-screen keyboard** (#239, #240, #241, #242): supports all six pen types reported by the touch controller and ignores pen-ID frames that do not signal pen lift, fixing broken or interrupted writing on the OnePlus Pencil Pro; the on-screen keyboard now classifies external keyboards by their primary device usage so Bluetooth active pens with auxiliary keyboard usages no longer hide it. Thanks to @snwct.
- **Bluetooth pairing** (#237, #238): constructs the Bluetooth HCI shim properly during startup and drops a stale readiness flag, fixing passive pairing failures with some Bluetooth Low Energy 5.0 peripherals. Thanks to @snwct.
- **Graphics and display** (#198, #233, #251, #256, #259): adds uniform simdgroup matrix multiply-add translation in Metal for graphics and machine-learning workloads (#256); bounds writable in-place textures to tile-store and buffer limits, fixing heap-corruption crashes in processes such as icon cache generation (#198, #259); and accepts identity color matrices cleanly when hardware color correction is inactive, avoiding spurious color-matrix errors during typing or window updates (#233, #251). Thanks to @wuyi-levard and @jimdeng1221.
- **Wi‑Fi stability and channel reporting** (#246, #247, #248): returns owned receive-exception link descriptors to the hardware pool instead of leaking them (#246); replaces stale scan entries when an access point changes its advertised network name (#247); and reports the wireless firmware's actual regulatory channels and bandwidths to macOS while fixing a channel-list stride overflow (#248). Thanks to @snwct.
- **State reporter** (#253, #254): fixes the background state reporter failing to settle and staying at high CPU when old crash or non-crash diagnostic files are present, and refreshes boot time on each scan so backward clock adjustments after boot do not hide new crash reports. Thanks to @snwct.

## 0.10.0

2026-12-14

This release focuses on performance, cursor and touch responsiveness, and compatibility fixes for the iOS Simulator and CoreML. Stripping leftover debug overhead from the kernel raises single-thread and eight-thread CPU performance by about 16% and 13% and lowers syscall and process-launch latency; the mouse pointer is now composited on a dedicated display hardware plane so moving it no longer slows down 120 Hz animations; the graphics driver enables persistent disk shader caching and raises the mapped GPU memory cap on 16 GB models from 7 GiB to 11 GiB. The repository also drops five small external dependencies, removes about 15,000 lines of duplicate headers, and standardizes internal driver and boot-argument names around this chip and tablet. Upgrade from `0.8.2`, `0.9.0` or `0.9.1` with `tools/install update`.

- **CPU and system responsiveness**: removes leftover debug checks and hot-path tracking from the kernel, scales the 4 KiB-page free-page reserve by physical RAM, and enables the global shared-region TLB on bare metal. Median of three runs of `erhai-bench cpu 3 8` on this tablet compared with `0.9.1`: single-thread score rises from 398.2 to 460.8 (+15.7%, against 451.5 under Ubuntu on the same tablet), and eight-thread from 2724.3 to 3070.6 (+12.7%, 3177.1 over a 6-second sustained run against 3250.5 under Ubuntu); `getppid` syscall latency drops from 419.4 ns to 355.4 ns (-15.3%, 278.6 ns on big cores, Ubuntu 167.9 ns), and `spawn /usr/bin/true` drops from 5.54 ms to 4.95 ms (-10.6%, Ubuntu 0.64 ms).
- **Hardware cursor**: adds a dedicated hardware cursor plane across the 3392×2400 dual-split display pipeline (covering left and right halves seamlessly across the center split and supporting cursor-only flips) while disabling general RGB and YUV layer detachment. Continuous cursor movement across the center split over a 120 Hz animation rises from 112.1 fps to 119.9 fps (+7.0%), with +132 hardware cursor flips, +131 cursor-only flips, zero fallback copies and zero underruns.
- **Touch responsiveness**: uses 65-byte reads, inline timestamps and a reused report buffer for finger touch frames, and adds a 100 ms processor boost on touch and keyboard-cover input (`erhai-bench touchlat` median submit latency 5.26 ms).
- **Shader cache and GPU memory cap** (#134): enables a persistent on-disk shader cache for Turnip (checking directory permissions in sandboxed apps and disabling disk caching cleanly when unwritable to avoid sandbox denials), supports embedding verified prebuilt builtin shader packs at build time, narrows partial render-pass regions to drawn bounds, and computes the paged GPU mapped-memory cap dynamically from RAM (`7168 → 11264 MiB` on 16 GB models, +57%). Desktop 120 Hz animations measure 116.5–119.97 fps, and settled idle system load measures 4.68 W (hottest 44.4 °C). Thanks to @bigshezhang.
- **iOS Simulator and CoreML** (#192, #208, #212, #223, #228, #232, #236): implements indirect argument buffer layouts via `metal2vulkan`, fixing crashes in some iOS Simulator apps (#223); implements local library loading, graphics buffer backing and shader function specialization needed by CoreML and Vision (#208); and keeps `com.apple.security.cryptexd` enabled so Xcode can mount iOS Simulator runtimes. Thanks to @wuyi-levard.
- **Dependencies and naming cleanup**: removes five small external repository lockfiles and runtime patch scripts, moves the nine kernel-collection linker scripts in-tree under `tools/build-support/kc/`, merges four duplicate shared-header trees (removing about 15,000 duplicate lines), and unifies internal drivers, boot arguments, sysctls, USB debug strings and Metal cache paths under `Sm8750*` / `sm8750-*` and `Erhai*` / `erhai-*`, retiring legacy `Piano*` identifiers (no legacy aliases kept during preview).

## 0.9.1

2026-12-13

This release fixes system push notifications: Wi‑Fi reports its real link quality to the system, and the push service connects at startup. It also brings community fixes for the iOS Simulator, the status bar and the installer, removes log spam during video encoding, and completes the display's recovery after deep sleep. Upgrade from `0.8.2` or `0.9.0` with `tools/install update`.

- **System push** (#190): nothing set the interface's link quality on 802.11 media (IOEthernetInterface sets it only for Ethernet media), so the LinkQuality configd published stayed off, apsd never connected, and signing in to iCloud could not finish. The driver now reports it with `ifnet_set_link_quality`: off until the link is authorized, then by the beacons' signal: good from -75 dBm (where macOS starts to roam), poor down to -82 dBm (802.11's minimum sensitivity at MCS 0), minimally viable below; abort is never reported. @wuyi-levard identified the root cause first, in #190.
- **Wi‑Fi signal strength**: while associated, the firmware's device counters are asked for every 5 seconds and the beacons' signal is taken as ath12k does (already dBm when the firmware offers service 178, otherwise plus the -95 dBm noise floor); it used to stay at the value scanned before joining. The `piano-wifi-l8stats` boot argument goes with it.
- **iOS Simulator** (#191, #221): Metal implements `newCommandQueueWithDescriptor:`, so the iOS Simulator starts and draws. Thanks to @wuyi-levard.
- **Status bar** (#222, #224): thermal state notifications are handled on the main thread, so the open panel no longer crashes. Thanks to @wuyi-levard.
- **Video encoding log** (#211): the SMMU fault snapshot is logged only when there is a fault; H.264 hardware encoding used to log two lines for every frame.
- **Display after deep sleep** (#203): the cold path's link rebuild writes PLL_OUTDIV_RATE, CLK_CFG0, CLK_CFG1's DSICLK_SEL and PERF_OPTIMIZE to the bonded slave PHY, as Linux's `dsi_pll_v7_2_program_slave` does. Based on #203 by @deanu.
- **Installation** (#209, #215, #216): the installer accepts project ID 24976 (the same tablet flashed with the global OxygenOS), thanks to @snwct; the installation guide explains how to move to slot A when slot B is active.

## 0.9.0

2026-12-12

This release improves performance and stability. The CPU now throttles at the hardware's thermal trip points, raising eight-thread performance by about 16%; after a GPU hang the system recovers by itself instead of logging the session out; storage, audio, sensors, the keyboard cover and the display also recover from errors on their own. Safari renders WebGL 2 on the GPU, and the torch works. Upgrade from `0.8.2` with `tools/install update`; from `0.8.0` or `0.8.1`, reinstall macOS only.

- **CPU thermal control**: the CPU starts throttling at 118 °C and the GPU at 105 °C, the trip points and step_wise rules Linux uses on this board; the body temperature follows the XO sensor's 88/90/100 °C, and the skin thermistor's reading is published. The CPU used to start throttling in steps at 80 °C. Median of three runs each of `erhai-bench cpu 60 8`: eight threads 2659 → 3089 (+16%), against 3249 on the same tablet under Ubuntu; no throttling even at the 103 °C peak.
- **Recovering from a GPU hang** (#196): when the GPU hangs on a process's work, the driver resets the GPU and skips that work; the process keeps its connection, WindowServer keeps compositing and the session is no longer logged out. The GPU is given up only when the reset itself fails. In testing, two real hangs each on Safari's GPU process and on WindowServer all recovered, with the session kept. Thanks to @wuyi-levard for the report.
- **GPU frequency**: the GPU starts with the same power-up and frequency sequences as Linux, and the whole fused frequency table is used, up to 1100 MHz; waiting for the GPU is event-driven instead of a 1 ms poll. Power Saver's GPU ceiling applies only with Low Power Mode on. Safari now renders WebGL 2 on the GPU, which reaches 1100 MHz under that load (in v0.8.x the GPU took no part).
- **Metal GPU families**: `supportsFamily` answers every caller the same: Mac2 supported, Apple4 and above not. Some callers used to get an untrue Apple-family answer.
- **Storage recovers from errors**: on a fatal controller status or a command timeout, the UFS host is reset as Linux's `ufshcd_err_handler` does and the commands in flight are sent again; in testing a reset took about 0.21 seconds and reads and writes worked afterwards. One error used to stop storage for the rest of the boot.
- **Audio, sensors and the keyboard recover from errors**: a full audio queue only drops packets, the DSP is set up again when its channel comes back, and the amplifier is probed again at the next open; sensor streams and auto-rotation retry with back-off instead of stopping after a few failures; when the keyboard cover's UART fails to start, it starts again the next time the cover is attached.
- **Display**: `swap_wait` reports completion only after the frame has latched, and returns a timeout when the caller's deadline passes; a latch timeout drops only that frame and the next frame is zero-copy as before (one failure used to turn zero-copy off for the rest of the boot); a lost vsync interrupt goes back to interrupt mode once it arrives; the gamma table and colour matrix report success only when the DPU actually applies them. The display's wait for GPU fences is woken by the interrupt.
- **Other recovery**: a CPU idle level is turned off only when the firmware explicitly refuses it; video decoding waits for its interrupt handler to leave before powering off, and an interrupt storm is judged per session.
- **Torch**: it used to go dark right after turning on: the channels of this tablet's second LED pair always read open, and the guard turned the whole torch off for it. As on Linux, it now turns off only for a short circuit, over-temperature, current limit or low supply, and the first LED pair stays lit at its rated 500 mA; at turn-on the module's temperature is read and the current reduced by Linux's rules.
- **Metal interfaces** (#193, #194, #195): render and compute pipelines report their compiled memory and threadgroup shape; a heap reports only the backing still allocated; texture view descriptors and parent resources can be queried, and views and external storage of PVRTC textures keep working as before. Thanks to @EnglandLobster.
- **Turnip** (#206): a failed command stream is reset before its buffers are reused, fixing crashes in several processes after a refused mapping (#197). Thanks to @wuyi-levard.
- **Microphone** (#202): the built-in microphone and speakers publish fixed IOAudio2 input and output sources, and invoking Siri no longer asks to connect a microphone (#199). Thanks to @wuyi-levard.
- **Code cleanup**: display, input and external-display code written for another tablet is removed, along with bring-up switches, boot arguments and test interfaces; Bluetooth powers up along one path; the external display trains its link and lists modes by Linux's rules; the on-screen keyboard tells the tablet's own keyboards by their Built-In property.

## 0.8.2

2026-12-12

This release improves the screen lock, charging and Wi‑Fi. How soon the screen lock asks for the password follows the system setting and survives a restart; chargers with PPS enter fast charging the way the stock system does; refreshing the Wi‑Fi menu scans again, and Wi‑Fi becomes the built-in primary interface `en0`. Unplugging and replugging the USB cable no longer needs a restart, several kernel interfaces are restricted to authorised callers, and about 55,000 lines of unused code are removed. Upgrading from `0.8.x` requires reinstalling macOS only.

- **Screen lock and password** (#153): the device keybag follows the screen lock, and how soon the password is required follows the Lock Screen setting: with Immediately, waking asks for the password; with 5 minutes, waking within 5 minutes of locking does not and waking later does; with Off, it never does. Widgets show placeholders while locked, as on a Mac. The kernel verifies a password unlock against the password hash (SALTED-SHA512-PBKDF2) in the tablet's user record, in about 0.16 seconds; the keybag stores neither the password nor a digest of it, and after an administrator resets the password, the new one works at once and the old one is rejected. The grace period is kept in NVRAM and survives a restart.
- **PPS fast charging** (#186): PPS is entered as the stock firmware does: the input is suspended before the first request, and the voltage is raised step by step until the charge pump switches, with no time limit; the earlier timeouts and retry cap are gone. In simulation, a charger that cuts its output when the load exceeds the request tripped twice and never reached fast charging before, and now does not trip, with 4.9 A through the pump; from the first request to fast charging took 13.8 → 9.3 seconds on a 3 A PPS charger and 9.2 → 4.7 seconds on a PPS-only charger.
- **Wi‑Fi scanning**: every live scan the menu or the system starts really scans (26 channels, about 2.2 seconds) and updates the list as soon as it ends; it used to be answered from the existing list, so a new network appeared only after a background scan. Joining a network no longer stops the background scan.
- **Wi‑Fi is en0**: Wi‑Fi is the built-in primary interface `en0` with the tablet's own MAC address (the same as NVRAM's ROM), as on a Mac. Changing the Wi‑Fi state is open only to system components holding the Wi‑Fi entitlement and to root.
- **Unplugging the USB cable** (#180): unplugging ends the device session, and plugging into a Mac or a hub sets it up again without a restart. Thanks to @EnglandLobster.
- **Interface access**: the charge limit accepts only root or the logged-in user, and suspending the charging input only root; the microphone and speaker drivers are open only to the system audio process, and volume and mute accept only root or the logged-in user; video encoding and decoding reach only the caller's own image buffers, where they used to reach other processes' as well. `SECURITY` describes these boundaries.
- **Code cleanup**: code that no build compiled (the imported charging driver, the uncompiled audio driver, a duplicate copy inside the USB host driver and others) and compatibility and migration code for older versions are removed, about 55,000 lines in all; each driver builds to the same result before and after.
- **Development builds**: a development image for a temporary boot carries its own boot files and boot manager and no longer writes `macos_esp`; a reset in the middle leaves the tablet in the installed system.

## 0.8.1

2026-12-11

This release makes desktop widgets show their content, adds joining hidden networks, and fixes charging that kept stopping on PPS chargers. The Lock Screen settings pane opens, and the boot menu now counts down 5 seconds. Upgrade from `0.8.0` with `tools/install update`.

- **Widgets** (#182, #189): the system keybag service answers lock-state queries (selectors 7, 17 and 35 on the device keybag) for every caller, as macOS does, so Weather, Calendar, Photos and other widgets show their content; a process holding an entitlement to authenticate or unlock the user (`console`, `device.verify`, `domain.select`, `stash.access`) that matches no rule, such as `loginwindow`, still cannot connect: the keybag never turns locked with the screen, and such a process that reads unlocked dismisses the lock screen on a wake; key wrapping and the keybag lifecycle stay limited to the existing callers.
- **Screen-lock grace period** (#153): the keybag service implements the grace period of `aks_set_configuration` / `aks_get_configuration`, so the Lock Screen pane opens and `sysadminctl -screenLock` no longer fails with `MKBDeviceSetGracePeriod error -1`; a change requires a passcode or ACM credential, and the value is kept in memory and does not yet affect whether a wake asks for the password.
- **Hidden networks** (#188): a scan that names a network the list does not name first sends a round of active probes carrying the name on 5 GHz and on 2.4 GHz and answers once the list is published; every other scan is answered from the list at once, as before.
- **PPS charging** (#186): a PPS session counts as delivered only once its pumps measure 300 mA, so a charger that cannot hold PPS charges steadily at 9 V and retries back off at 30, 120 and 480 seconds (PPS used to be retried about every 30 seconds, each try suspending the input; in a 15-minute simulation the time without input fell from 155 to 35 seconds). `ErhaiPump` adds each retry's reason, `LastRetry`, and readings, `RearmDiffMV`, `RearmIbusMA` and `RearmSetMV`.
- **Full when warm** (#165): a full at the warm region's float voltage above 45 °C and below 100% no longer reports `FullyCharged`; it shows as not charging and charging resumes once the battery cools, as on the stock system.
- **USB cold start** (#179): when the firmware leaves the USB30 clocks off and the shared SMMU identity domain is in use, power-up and the stopped device are prepared before the stream is configured. Thanks to @EnglandLobster.
- **Boot menu** (#174): the multi-OS menu's default countdown goes from 3 to 5 seconds.
- **Documentation**: the installation guide warns against ColorOS 17 (community reports say its bootloader cannot enter fastboot); `SECURITY` describes the keybag service's lock state and grace period.

## 0.8.0

2026-12-11

Major release: deep sleep, with the chip's CX power domain off during sleep (0 → 98–99% of the time); macOS's system and data volumes share one APFS container, laid out as on a Mac, with about 29 GB more space for user data. Upgrading from `0.7.x` reinstalls macOS only (`tools/install --keep-android-linux`): macOS's files are erased, while Android and Linux are kept with their data.

- **Deep sleep**: during sleep the CX power domain is off and memory in self-refresh; in six consecutive 60-second sleeps CX was off 98–99% of the time (0 in every earlier version), every sleep woke on time, and graphics, touch, display, storage, Wi-Fi, Bluetooth, video decoding and the speakers worked after the wake. The sleep set withdraws the boot chain's and the unused HLOS BCM votes; Wi-Fi's PCIe0 suspends in Linux's order; the image of the SoC control processor (SoCCP, which handles USB Type-C and charging) is started so that it parks in D3, and its bus path is unvoted asleep; the PMIC RTC alarm feeds the s2idle watchdog. At the GPU's power-off the two shared RCGs are parked on XO without writing the rate back into CFG, and the three always-on branches stay enabled, as Linux's `clk_rcg2_shared_disable` and `clk_branch2_aon_ops` do: the CFG written back used to point, after CX had been off, at sources that no longer ran, and the GPU's CX GDSC stalled in its power-up.
- **Single-container disk layout**: `macos_root` (the system volume, a fixed ~51.5 GB) and `macos_data` (the data volume, 185.7 GB) become one `macos` partition holding one APFS container, where the system, data and Preboot volumes form a volume group as on a Mac; the system volume and Preboot use only about 21.7 GB. On the 512 GB model the space available for user data after installation grows from about 184 GB to 212.8 GB (same initial data, +16%). The OS cryptex lives on the Preboot volume and launchd's dyld loads it the way Apple's does (the imported patch's flag that skipped cryptex loading is gone, and `/chosen` carries `boot-uuid`). The tools that build the volume group offline come from macOS-DroidVM.
- **Apple Account**: signing in with an Apple Account and to the App Store works; iCloud is not yet available.
- **Reinstalling macOS only**: `install --keep-android-linux` replaces only macOS's partitions and contents, and keeps the stock partitions, `userdata` and `linux_*` (table entries and data), the tablet's identity and the menu settings; it refuses before writing when a partition would move, when the layout and the installed `boot_a` disagree on Android, or when the identity file is missing or unreadable. `resume` finishes an interrupted run.
- **Installer serial port**: the RAM installer's serial port is opened once udev has made its `/dev/serial/by-id` link (its permissions set), fixing an occasional permission error after `boot_a` is re-hooked.
- **Bundle packing**: fixes the system disk store image being packed with a misplaced read position (data ranges landed in the wrong place under Python 3.14's 128 KiB read-ahead); adds a reset test of the store's flush contract.
- **SMB and NFS shares** (#176): the desktop kernel collection keeps `smbfs`, `nfs` and `autofs`. The builder moves the code of kept extensions that overlap the kernel's code segment into space the dropped extensions leave (rewriting ADRPs, chained pointers, segments and sections, symbols and function starts); these extensions did not fit in the collection before.
- **Speakers** (#171): an amplifier counts as ready on Linux's conditions, fixing speakers that stayed silent after boot on some units.
- **Battery health** (#166): publishes the health fields of `AppleSmartBatteryPack` and `BatteryData`, so the battery condition is normal again and the maximum capacity and cycle count show; the pack's serial number is a constant, not the chip ID. Thanks to @wuyi-levard (#178).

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
