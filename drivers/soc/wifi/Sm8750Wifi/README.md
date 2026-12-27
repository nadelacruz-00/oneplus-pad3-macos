# Sm8750Wifi

The Qualcomm WCN7860 Wi-Fi (PCI 17cb:110e on PCIe0, `pcie@1c00000`) for native macOS 27 on piano. **Levels 1 to 6**: the survey,
the power sequence, the PCIe0 link, the firmware over MHI, the WLAN firmware's QMI service over the chip's IPC router channels,
and then the copy engine, the host transport, the firmware's message interface and a passive scan. Each level includes the ones
below it, each stops the ladder where it fails (leaving WLAN_EN low and PERST# asserted), and nothing runs without `sm8750-wifi`.
Nothing above level 1 has run on hardware yet: read one boot's log before raising the level.

- `sm8750-wifi=1`: GCC (the PCIe0 and PHY power domains, resets, branch clocks and votes), TCSR, TLMM (WLAN_EN, SW_CTRL, PERST#,
  CLKREQ#, WAKE#), the controller (PARF, DBI, iATU) and the PHY (PCS) only when powered and clocked, the SMMU entries of streams
  0x1400/0x1401, the supplies' RPMh resources in the AOP command database. Every MMIO access is a load.
  `sm8750-wifi-spmi=1` adds the supplies' PMIC regulators and the BT_EN / sleep clock pins over the SPMI observer channel (the only
  stores: that channel's read commands).
- `sm8750-wifi=2`: the six PMU rails by RPMh on apps DRV-2 (mode NPM, the voltage piano's own DT asks for, enable — one transaction
  per rail under Sm8750Gpu's DRV-2 lock), with the PMIC read back before and after; PERST# low, CLKREQ# to its PCIe function,
  WLAN_EN low 150 ms then high, the PMU's 50 ms, SW_CTRL read. The PCIe PHY's two LDOs — one of them the UFS PHY's PLL supply — get
  no command at all and are only checked for not having moved.
- `sm8750-wifi=3`: the PCIe NoC's bus clock manager `SN4` voted first (the chip's DMA path, as pcie-qcom votes it before the
  controller's clocks; withdrawn wherever the chip is given up; `sm8750-wifi-noc=0` skips it), the GDSCs out of collapse, the
  aux/rchng RCG sources, the branch votes (under Sm8750Gpu's GCC vote lock), the
  TCSR reference gate, the two block resets, the PARF set-up, the 128-write QMP v7 PHY sequence, the endpoint's BDF-to-SID entry,
  the root port, PERST# released at least 100 ms after it went low, the LTSSM, L0, the configuration window and `17cb:110e`, the
  memory window, BAR0's size and address, and stream 0x1401 through an SMMU bypass context bank.
- `sm8750-wifi=4`: a 24 MiB DMA window, BAR0's MHI block, `image/peach/amss20.bin` read at run time from the tablet's own `modem_a`
  (never from this repository) and checked in the window against the stock file's SHA-256, then what the chip's own host does
  before the doorbell (`WifiPbl.h`): ath12k's whole power-on reset of the chip (`sm8750-wifi-socreset=0` skips it), the BHIe
  receive vector block cleared, MSI on and taken by the root port's own receiver (`WifiIrq.h`); BHI for the boot
  loader (its status cleared first), the MHI contexts once the device reports READY (`sm8750-wifi-ctxearly=1` also writes them
  before the doorbell, as the boots before 2026-11-12's fourth round did), BHIe for the second ELF, mission mode. Polled. The
  MHI/BHI/BHIe block is logged before the doorbell, every change of its status words while waiting, the TLP counters of both
  ends of the link (`sm8750-wifi-ras=0`), and after a failure where the chip's DMA went (PCI status, AER, the SMMU's faults, the
  interrupts taken, whether the image is still the stock one) (docs/drivers/wifi.md sections 10.21 and 10.23). Since the fifth round (§10.24):
  the crash dump's segments and vector table are given to the chip right after the receive block's clear (`sm8750-wifi-rddm=0`
  skips it), and read back and decoded whenever the firmware later reports its crash dump environment or a system error; the
  ladder's lines from the doorbell on are held (`sm8750-wifi-defer=0`), since a console line held this thread for 2 s right
  after mission mode in wifi-4a, and since the sixth round printed by a helper thread at every phase change and within a second,
  which also watches each level's hard deadline (`sm8750-wifi-deadline`, §10.25); mission mode asserts the device wake doorbell
  (`sm8750-wifi-wake=0`); the MHI rings sit at multiples of their own length and the context arrays on pages of their own, as the
  MHI host allocates them.
- `sm8750-wifi=5`: the chip's two IPC router channels (20 out, 21 in) over MHI with their rings and 8 KiB buffers in the same
  window (64 MiB by default at this level), the IPC router itself (hello, the firmware's service announcement), and the WLAN
  firmware's QMI service: the radio's capability, the indication registration, the host capability, the firmware's memory regions
  answered out of the window, the chip's capability, the regulatory database and the China-region board file in 6 KiB segments,
  the PHY and auxiliary microcodes by address, the trace configuration, and the firmware's ready indication — the level's gate.
  Every file is read at run time from the tablet's own `modem_a`. `sm8750-wifi-mode=1` also sends the firmware's options, the host's
  copy-engine configuration (with the shadow register list under `sm8750-wifi-shadow=1`) and the mode, which is level 6's doorway;
  `sm8750-wifi-iova=1` gives the endpoint's stream a translating context bank whose 32-bit window maps the DMA window, the only way
  to hand this chip a 32-bit address (piano's XNU memory is all above 4 GiB).
- `sm8750-wifi=6`: the copy engine's four pipes in the same window (a source, a destination and a destination-status ring each,
  programmed through BAR0's window register, read through the chip's own pointers in host memory), the host transport's
  handshake (its ready message, the firmware's message interface connected, set-up complete, the credit accounting), that
  interface's service-ready and ready events, the host's initialisation with this chip's 72-word resource configuration, a
  station virtual device, and a **passive scan**: the networks it finds are logged (the address masked unless
  `sm8750-wifi-bssid=1`) and published as the property `sm8750-wifi-scan`. Then the teardown: the scan stopped, the device
  deleted, the rings disabled. `sm8750-wifi-band=0` scans only the 2.4 GHz band; `sm8750-wifi-wmitimeout` and
  `sm8750-wifi-scanwait` are the deadlines. `sm8750-wifi=6` implies `sm8750-wifi-mode=1`. No association, no keys, no data path.
- `sm8750-wifi=7`: level 6 keeps its virtual device and the transport after the scan, and **the join** runs on them
  (`WifiSta.h`, docs/drivers/wifi.md §13.3): the network of the join profile (`machdep.sm8750_wifi_join`, written by root;
  waited for up to `sm8750-wifi-l7wait` ms) chosen from the scan list — the strongest access point of the name, a 5 GHz one first
  — then the station's parameters (802.3 both ways, power save off), the peer and its HTT peer map, its default routing and 17
  reorder queues, the start on the network's channel, Open System authentication and the association request as management
  frames, the peer's association (WPA2: the four-way handshake still to come), the station up; watched for
  `sm8750-wifi-l7hold` ms or until the access point ends it, then taken down. The log has states, status codes, the AID and
  lengths, never a name, an address or a key. `sm8750-wifi-l7=N` switches its pieces (WifiSta.h `kStaFlag*`).
- The macOS side (`Sm8750WifiEthernet.cpp`, its own kext): an `IOEthernetController` on Sm8750Wifi publishing the built-in
  primary `en0`, **link down** until the station's port opens. Sm8750Wifi carries what a Mac's device tree carries on its Wi-Fi
  function (`built-in`, `network-interface-unit-en` = 0, `local-mac-address`) and registers at its start, at every level, so
  `en0` is there from the boot on whatever the firmware and the radio do. The scan list stays Sm8750Wifi's property; on the
  tablet `tooling/native/sm8750-wifi` prints it (addresses masked, `--full` for all of it, `status` for the ladder's result).
- Power: the radio is off below `sm8750-wifi=2`; from there the driver joins the power tree and a suspend stops the radio (the
  scan, the device, the rings, then WLAN_EN low and PERST# asserted), with nothing brought back on the wake.

Design, hardware facts, the bring-up ladder, the macOS side, the per-level test procedure with its expected lines and failure
meanings: `docs/drivers/wifi.md`.

| File | What |
|---|---|
| `Sm8750Wifi.cpp` | the IOService on IOPlatformExpertDevice: the survey thread, the mapped windows, the logged writes, the RPMh transactions, the SPMI reads, the SMMU stream, the DMA window, BAR0, the levels' reports and the `sm8750-wifi-survey` / `sm8750-wifi-link` properties |
| `WifiSurvey.h` | portable: what level 1 reads and the gates that keep it off unpowered blocks (no store in the file), decoders, the SMMU scan, the cmd-db lookup, the PMIC survey |
| `WifiBringup.h` | portable: levels 2 and 3 — the writes, their order, read-backs, bounded polls, what each failure leaves behind |
| `WifiPhySeq.h` | the PHY sequence table and its provenance note (PaganiWifi, from the 13T's vendor device tree) |
| `WifiMhi.h` | portable: the firmware file's layout, the DMA arena, the BHIe vector table, the BHI/BHIe boot machine, the MHI contexts |
| `WifiPbl.h` | portable: level 4 before the doorbell — the chip's power-on reset, the endpoint's MSI switched on, the RAS DES TLP counters, the image hashed as the chip reads it |
| `WifiIrq.h` | portable: the interrupt from level 4 on — the root port's MSI receiver (GIC SPI 141), masked by the first MSI until the ladder's thread sleeps again, and that thread's sleep: until an interrupt, another thread's kick or a deadline, a second at most, 10 ms while interrupts are lost |
| `WifiSha256.h` | portable SHA-256 (FIPS 180-4) for that check, after Sm8750Audio's (`UPSTREAM`) |
| `WifiChannels.h` | portable: level 5's transport — the two IPC router channels' contexts and rings, their preparation and start commands, the receive buffers (only on a running channel 21), a send, the event walk (a completion names the ring element: per-element buffer records and the host's read pointer, §10.25), and the M0 answer |
| `WifiRddm.h` | portable: the firmware's crash dump (RDDM) over BHIe — the segments and vector table given before the boot, the receive status, and the bounded decode (the header's files, the failure reason, error-like strings only when there is no reason; the serial masked) |
| `WifiQmi.h` | portable: the QMI message writer and the typed readers over the copied codec's parse |
| `WifiWlfw.h` | portable: the WLAN firmware's message set and the step machine, the memory answer, the downloads, the copy-engine configuration and the shadow list, every answer and indication to the owner with its result and error codes, the board file for a board identifier |
| `WifiSmmuWindow.h` | portable: the 32-bit window for stream 0x1401 (a translating context bank and its two-page table), copies of Sm8750Dpu's and Sm8750UsbHost's SMMU pieces (`UPSTREAM`) |
| `WifiQrtr.c/.h` | the IPC router and QMI codec, a copy of Sm8750Power's with its additions and one change, the flow-control answer naming our port (P21; `UPSTREAM`; Sm8750Power is not modified) |
| `WifiFirmware.c/.h` | the firmware ranges read in place from `modem_a` through NativeUfs (no file is held whole) |
| `WifiCe.h` | portable: level 6's copy engine — the three rings of a pipe, their registers, a send, the receive buffers, the event walk, the teardown |
| `WifiHtc.h` | portable: the host transport — the header, the ready message, a service connected, set-up complete, the credit records |
| `WifiWmi.h` | portable: the firmware's message interface — the codec, the initialisation, the capability and ready events, a virtual device, the scan, the management-frame parse and the scan list |
| `WifiLink.h` | portable: level 6's ladder over those three, as one step machine with a clock and one outstanding command; with level 7 it keeps the device after the scan and hands its transport over (an event hook, `linkSendWmi`) |
| `WifiSta.h` | portable: level 7, the join — the profile's network chosen from the scan list, the station's parameters, the peer and its HTT peer map, its default routing and 17 reorder queues, the start, Open System authentication, the association, the peer's association, the station up, the watch, the teardown |
| `WifiNameScan.h` | portable: level 7, the menu's scans for names the scan list does not name (networks that hide them: "Join Other Network", the auto-join of a saved hidden network) — active scans whose probes carry the names, 5 GHz then 2.4 GHz; the SCAN_REQ returns at once and the scan's end is reported when they ran |
| `WifiDp.h` | portable: level 8, the data path — the transmit, completion, reorder, exception, release and idle link rings the host programs itself, the reorder unit's set-up, the receive ring selection, the receive turn (frames out of their buffers, EAPOL told apart, every buffer posted again) and a frame sent |
| `WifiNet.h`, `Sm8750WifiNet.h` | the network boundary (docs §13.7): `Sm8750WifiNet.h` is the C contract en0 and user space include (the in-kernel frame interface, the 802.1X port's messages); `WifiNet.h` its portable side (the messages read and built, EAPOL frames wrapped, the handshake's messages named, the frame queue, the keys' order) |
| `WifiDot11.h` | portable: the 802.11 frames of the join (authentication, association request with the RSN element, the answers, deauthentication), from IEEE 802.11 |
| `WifiProfile.h` | the join profile's structure and rules, shared with `tooling/native/sm8750-wifi-join` |
| `Sm8750WifiEthernet.cpp` | the macOS side: the built-in primary `en0`, and with level 8 the station's 802.3 frames and link through Sm8750Wifi's boundary; its own kext, matched on Sm8750Wifi from the boot on, linked against Sm8750Wifi |
| `WifiHw.h` | the register facts, each with its source |
| `SpmiObserver.h`, `SmmuStream.h`, `FatVolume.c/.h` | copies of Sm8750Power's and Sm8750Dwc3's (`UPSTREAM`; those packages are not modified) |
| `tests/wifi_host.cpp` | host tests of level 1 against register models (gates, decoders, SMMU, cmd-db, PMIC) |
| `tests/bringup_host.cpp` | host tests of levels 2–4: the rail votes and their rules, the pin and PHY order, the link polls and timeouts, configuration space and BAR sizing, the MHI boot, each with injected faults |
| `tests/irq_host.cpp` | host tests of the interrupt: the receiver against a model of its registers and line, the sleep call by call and against a chip on another thread |
| `tests/qmi_host.cpp` | host tests of level 5: the QMI codec, the copied router, the two MHI channels, the firmware's service and the 32-bit window, each with injected faults |
| `tests/wmi_host.cpp` | host tests of level 6: the copy engine's registers and rings against a model of the chip, the transport's handshake and credits, the initialisation's TLVs, the scan and its list, the hand-off to level 7, each with injected faults |
| `tests/assoc_host.cpp`, `tests/sta_host.cpp` | host tests of level 7: its messages read back as the firmware reads them; the frames, the choice, the reorder queues, the peer map and the whole join against a firmware and access-point model (refusals, silence, a late profile, a disconnect, a stop), and the menu's scans for hidden networks' names before their join |
| `tests/dp_host.cpp`, `tests/net_host.cpp` | host tests of level 8: the rings' registers, the received frames and their buffers, a frame sent and its completion against a ring model; the 802.1X port's messages, the EAPOL frames, the frame queue and the keys' order |

Build: `tooling/k27/build-native-sm8750-wifi.sh` (the four host test programs, the `FatVolume.c` drift check, the objects, the
import check) and `tooling/k27/build-native-sm8750-wifi-ethernet.sh` for the macOS side. Both are in
`configs/k27-native-kexts.txt`, Sm8750Wifi after Sm8750Gpu and NativeUfs (whose symbols it links against) and Sm8750WifiEthernet
after Sm8750Wifi; both are inert without `sm8750-wifi` (the Ethernet one without `sm8750-wifi=6`). No firmware is in the build.
Sources and licences: `UPSTREAM`, `LICENSE` (BSD-2-Clause-Patent).
