# Sm8750UsbHost

The one owner of the Type-C port, on one thread: it takes the DSP's facts, sets the port's switch, runs the external display's pass, and
lends the DWC3 at `usb@a600000` from Sm8750Dwc3 to Apple's xHCI driver through `Sm8750UsbHostNub` while the partner is a peripheral; at
the end of the session the controller goes back to device mode. `sm8750-usbhost=1` turns it on; it needs `sm8750-usb-handoff=1` and
`sm8750-usb-smmu=2` on Sm8750Dwc3's side. The thread runs only when something of the port changes.

| File | What |
|---|---|
| `Sm8750UsbHost.cpp` | the IOService: the port's thread, the loan's steps, the nub and its interrupt, the published properties |
| `PortNotification.h` | the DSP's port notification, decoded, and what the connector's pins carry by it |
| `Ucsi.h` | the connector status, decoded |
| `PortRole.h` | who has the controller: the session's view of the port, its start and its end |
| `Usbss.cpp` | the port's analog switch (WCD939x-USBSS): D+/D- lent to the charge pump, AUX on the SBU pair |
| `XhciHost.h` | the host switch and back, the xHCI's halt and reset; every store through a Hal |
| `NubInterrupt.h` | the nub's interrupt source as IOService's contract wants it |
| `HostTrace.h` | the loan's last step in PMIC SDAM2, read back after a reset |
| `UsbHostHw.h` | register facts, each block with its source |

**The port.** ErhaiPower alone drives UCSI and acknowledges the notifications; this driver reads its connector snapshot
(`sm8750_usbc_observation`) and the notifications. The pins come from the notification: AUX is on the SBU pair for as long as they carry
DisplayPort, and Sm8750Dp gets the lanes, the orientation and HPD (`Sm8750UsbcPort.h`). The data role follows the partner type: a UFP (or
a powered cable with one) is host, whichever way the power flows; anything else and an empty port is device, so the debug cable always
finds the gadget. Host mode starts 1 s after the peripheral came. The session then follows the last committed status: a pending
notification, a lost link or an expired snapshot leaves it standing, as Linux keeps the USB role until the next connector status
(`ucsi.c`). A detach UCSI confirmed (the count on IOResources, `ErhaiUsbcPresence`) or a committed status whose partner is no UFP ends it.

**A pass.** The switch, then the display, then the session, whose start and stop take seconds; a change of the port cuts the display's
waits short. Before the system sleeps the display is down before the thread answers the power tree, and Sm8750Dwc3, its power parent,
gates the PHY after that.

**The loan.** Sm8750Dwc3 releases the controller (the gadget halted, the repeater in host mode), the DWC3 is switched to host with
QSCRATCH stores only while the glue clocks read on, and Apple's driver starts on the nub. Stream 0x40 keeps Sm8750Dwc3's identity map
(`drivers/common/smmu/SmmuIdentity.h`) across both roles. The controller goes back at every end: when Apple's driver does not stop
within 5 s the xHCI is halted and reset under it, and no host session starts before that driver is gone. The gadget then enumerates
afresh.

**The interrupt.** Apple's driver registers the nub's source, unregisters it when its event source leaves the work loop and registers
it again within one session. Only the end of the session refuses enables. The source is SPI 133, lent with the controller; after an
interrupt storm a thread polls every millisecond while the source is enabled.

**What it publishes.** `sm8750-usbhost-port` (the partner, what the pins carry, who has the controller), `sm8750-usbhost-last-loan` (the
last loan's steps and times), `sm8750-usbhost-last-reset` and `sm8750-usbhost-last-step` (a loan the previous boot did not end).

Host tests: `tests/` here and `../tests/`. Sources: `UPSTREAM`; licence: `LICENSE` (BSD-2-Clause-Patent).
