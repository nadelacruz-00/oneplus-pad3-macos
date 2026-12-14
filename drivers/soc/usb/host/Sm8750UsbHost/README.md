# Sm8750UsbHost

USB host mode and the Type-C port of piano for native macOS 27: the DWC3 at `usb@a600000` as an xHCI (its first 32 KiB), the
QMP USB3/DP combo PHY's Type-C mux, the DIO4485 SBU switch, the PMIH010x Type-C block, and the DSP's port notifications and UCSI
connector status (levels 3 and 4, from ErhaiPower). Separate from Sm8750Dwc3 (the device-mode debug console keeps the
controller unless a host level is asked for, or both sides' hand-off switches are on).

- `sm8750-usbhost=1`: the Type-C state (PMIC Type-C block and the eUSB2 repeater, over the SPMI observer channel), the orientation
  line gpio61 and the DIO4485's bus pins, the USB power domains and clocks, the DWC3 role (GCTL.PRTCAPDIR) and glue words, the
  xHCI capability words (only when the core is powered and clocked), the xHCI operational/port/extended-capability words (only in
  host or OTG mode), the QMP PHY's DP_COM/PCS words (only when the PHY is powered and clocked), the orientation witnesses and the
  role the policy would choose. Every MMIO access is a load; the only store is the SPMI observer's read command.
- `sm8750-usbhost=2`: the same, then a watch of the port (a line for each plug, unplug or orientation change).
- `sm8750-usbhost=3` / `=4` (H3/H4; needs `sm8750-power=2`): the survey, then the port manager: the DSP's port notifications through
  the port events (3), and the UCSI connector status ErhaiPower reads at every change (4, the snapshot of
  `Sm8750UsbcContract.h`). The role (device with nothing attached,
  host for a UFP), whether we source VBUS, and the orientation with its witnesses (UCSI 2.x, the port notification, gpio61) are
  published as `sm8750-usbhost-*` properties; event-driven (no timer while nothing is in flight). `sm8750-usbhost-handoff=5|6`
  (default 0) switches the controller with the decision: Sm8750Dwc3 released and reclaimed (`sm8750-usb-handoff=1` on its side), host
  with our probe (5) or Apple's xHCI (6).
- `sm8750-usbhost=5` (H5, writes): the survey, then host mode with our own minimal xHCI probe: stream 0x40 through an SMMU bypass
  bank, the DWC3 switched to host (glue stores only with the clocks re-read on), halt + HCRST, rings in a non-cacheable DMA region,
  a No-Op command, the root ports' connection (and with `-reset=1` a USB 2 port reset), a port watch; `-back=S` returns to device
  mode. Polled. Refused while Sm8750Dwc3 owns the controller (`sm8750-usb>=2`), except a timed hand-off.
- `sm8750-usbhost=6` (H6 preparation, path A1, writes): the same switch and probe, stream 0x40 identity-mapped write-back, then
  Apple's `AppleUSBXHCI` on `Sm8750UsbHostNub` through the codeless personality of `tooling/k27/kext/Sm8750UsbHostStack.json`. Needs
  a collection built with `SM8750_USBHOST_STACK=1`; refused with `sm8750-usb>=2`.

Design, hardware facts, the macOS-side verdict, the bring-up ladder, the test images and their expected lines:
`docs/drivers/usb-host.md`.

| File | What |
|---|---|
| `Sm8750UsbHost.cpp` | the IOService on IOPlatformExpertDevice; the survey thread, its log lines, the watch, the `sm8750-usbhost-survey` property; levels 3 and 4 (the port events' and snapshot's client, the port manager's loop, the properties, the live host session and Sm8750Dwc3's hand-off); levels 5 and 6 (KernelHal, DMA region, SMMU route, `Sm8750UsbHostNub` and its interrupt, the Apple-stack watch, `sm8750-usbhost-host`) |
| `Ucsi.h` | portable: UCSI's framing on GLINK, the mailbox, CCI, the commands, GET_CAPABILITY / CONNECTOR_CAPABILITY / CONNECTOR_STATUS / ERROR_STATUS, the supported-notifications rule, the port notification |
| `UcsiClient.h` | portable: the UCSI client (init, commands with their acknowledgements, connector changes, the poll fallback, failures and retries, SET_UOR as a test switch) |
| `PortRole.h` | portable: the port's witnesses together (role, power direction, orientation), the session's view of the port (the committed status, ErhaiPower's detach count) and the role switch (debounce, device at once, no retry after a failure) |
| `UsbHostSurvey.h` | portable: what level 1 loads and under which gate (no store in the file), the decoders (DWC3, xHCI, QMP, PMIC Type-C), the orientation witnesses, the role policy |
| `XhciHost.h` | portable: the host switch and back, the xHCI probe (reset, rings, run, No-Op, ports, stop), every store through a Hal |
| `SmmuIdentity.h` | portable: stream 0x40 through an identity-mapped write-back stage 1 context bank (after QcomDwc3) |
| `UsbHostHw.h` | the facts, each block with its source |
| `tests/usbhost_host.cpp` | host tests of the survey against register models (what is and is never loaded, the gates, the decoders, the walk's bounds, the policy) |
| `tests/xhcihost_host.cpp` | host tests of level 5 against a model of the core, the glue, the GCC gates and an xHCI executing its rings (gates, order, hi-lo, No-Op, wraps, ports) |
| `tests/smmu_identity_host.cpp` | host tests of the identity map against a model of piano's apps SMMU |
| `tests/ucsi_host.cpp` | host tests of the UCSI client, the witnesses and the switch against a simulated PPM (1.10 and 2.0; plugs, the Mac, a dock's swap, unplugs, no notifications, BUSY, stuck and refused writes, a generation's end, SET_UOR accepted/unsupported/rejected, a change storm, a bogus connector) |

Build: `tooling/k27/build-native-sm8750-usbhost.sh` (the four host tests, a store check of the survey headers, the objects, the import
check). Sm8750UsbHost is in `configs/k27-native-kexts.txt` after Sm8750Power (it links ErhaiPower's `sm8750_usbc_*` and the port events'
`sm8750_port_*` functions by name;
its descriptor names `org.erhai.driver.Sm8750Power`) and inert without `sm8750-usbhost`. It includes
`package/Sm8750Dwc3/{Sm8750UsbHw.h,SmmuStream.h,UsbHandoff.h}`, `package/Sm8750Power/{SpmiObserver.h,ChargerPmic.h}`,
`package/include/Sm8750UsbcContract.h` and `package/common/Sm8750Irq.h` (not copied). Apple's host stack for level 6: `SM8750_USBHOST_STACK=1 tooling/k27/build-native-image.sh`
(`package/Sm8750UsbHostStandIn`, `tooling/k27/kext/Sm8750UsbHostStack.json`, `tooling/k27/check-usbhost-stack.py`). Sources and
licences: `UPSTREAM`, `LICENSE` (BSD-2-Clause-Patent).

A2b uses `sm8750-usbhost=4 sm8750-usbhost-handoff=6 sm8750-usb-handoff=1
sm8750-usbhost-smmu=2 sm8750-usb-smmu=2 sm8750-usbhost-back=60` with the A2 stack
linked. Sm8750Dwc3 is the only SID 0x40 initializer, before gadget DMA; it keeps
the 36-bit WB identity table pinned across both roles. The borrower checks the
route, ASID, bank and valid faults before lending. Required SCTLR bits are 0x27;
ASIDPNE and observed TCR2 TBI readback are reported without false rejection.

The loan budget starts before the host switch. A detach UCSI confirmed, a
committed status whose partner is no UFP, or the deadline ends it; after a role
loss or expiry the same connection cannot re-enter, after a detach the next
connection can. Device halt,
Apple stop, xHCI reset, device role and gadget reclaim must each be confirmed.
An unconfirmed stop pins DMA/controller ownership for the image's boot guard.
The gadget then enumerates CDC and its network function afresh and replays its
console. Their recovery is a tablet acceptance condition, not implied by host
model tests.

With the additional diagnostic-only `sm8750-usbhost-test-loan=1`, root writes
`kern.sm8750_usbhost_loan=1` once after confirming console and ssh. This bypasses
the partner/VBUS entry policy to test an empty root port; it does not assert VBUS
negotiation or source power. The deadline still applies even with no partner,
no port event, or no further control-channel traffic. Normal role entry is
suppressed in this diagnostic mode. Apple's driver sets USBCMD.EWE, so even an
empty port gives an MFINDEX Wrap Event every 2.048 s: the watch's interrupt
counts and ERDP show whether events reach Apple's handler.

The nub's interrupt source follows IOService's contract (`NubInterrupt.h`):
Apple's driver registers it, unregisters it when its event source leaves the
work loop and registers it again within one session, and every registration
can be enabled. Only the end of the session refuses enables. The source is
SPI 133, taken at Apple's first registration unless the gadget holds it
(`sm8750-usb-irq=1`); then, or after an interrupt storm, a thread polls every
millisecond while the source is enabled. Tests: `tests/smmu_identity_host.cpp` covers hardware-shaped
readback, ownership changes, rollback and bounded loan decisions.

ErhaiPower alone drives the UCSI mailbox. Sm8750UsbHost reads its locked
connector snapshot (`sm8750_usbc_observation`); it never sends
reset/ACK/SET_UOR.
The snapshot preserves the accepted status layout (including UCSI 2.x
orientation) and expires independently of publisher progress. Host mode is
entered on a fresh snapshot only. The session then follows the last committed
status: a pending notification, link loss or an expired snapshot leaves it
standing, as Linux keeps the USB role until the next connector status
(`ucsi.c`), and the detach count ErhaiPower publishes on IOResources
(`ErhaiUsbcPresence`) ends the connection at each detach UCSI confirmed.
The diagnostic loan waits for a fresh snapshot, but does not claim a VBUS
source or request a role swap. The A2 class is checked before releasing CDC.

The Apple DMA readback gate checks DCBAAP, ERSTBA and ERDP against the identity
window. CRCR is status evidence only: xHCI 5.4.5, Table 5-24 specifies that its
command-ring pointer always reads zero. Checking that value as a DMA address
rejected usb-a2c after the DWC3 host switch and H5 No-Op had already succeeded.
`AppleDmaReadback.h` keeps the readable-pointer checks and reports which one
failed; loan-start failures log their step before cleanup. This gate does not
prove Apple's command DMA or peripheral enumeration. The existing deadline,
Apple stop, callback drain and gadget reclaim requirements still apply.
