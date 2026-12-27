// SPDX-License-Identifier: BSD-2-Clause-Patent
// The USB-C port as its one owner, Sm8750UsbHost, shows it to the external display's driver. The owner's thread decides what the pins
// carry, sets the switches, then runs the display's pass and the USB session's step, in this order, whenever something changed.
#ifndef SM8750_USBC_PORT_H
#define SM8750_USBC_PORT_H
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
struct Sm8750PortDisplay {
    uint8_t lanes;          // DisplayPort's on the connector, AUX on the SBU pins with them: 4, 2 beside USB 3, or 0
    uint8_t orientation;    // 0 normal, 1 reverse
    bool hpd;               // a display is there
    bool awake;             // false: the system is about to sleep, and waits for this pass
    uint32_t plugs, irqs;   // times hpd rose, and its interrupts
};
// Registers the display's pass, for the rest of the boot; the port's owner may start later.
void sm8750_port_display(void (*pass)(void *context, const struct Sm8750PortDisplay *port), void *context);
// Asks for a pass.
void sm8750_port_kick(void);
// In a pass: whether the port changed since it began, so that waiting any longer is for nothing.
bool sm8750_port_stale(void);
// In a pass: what the display needs of the USB-C PHY it shares with USB 3, on or off. The PHY stays as it is while USB 3 runs beside
// the display. False: it did not come up, or USB 3 runs on other pins.
bool sm8750_port_phy(bool on, uint8_t lanes, uint8_t orientation);
#ifdef __cplusplus
}
#endif
#endif
