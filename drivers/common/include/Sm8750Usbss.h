// SPDX-License-Identifier: BSD-2-Clause-Patent
// The analog switch of the USB-C port (WCD939x-USBSS), Sm8750UsbHost's: D+/D- to the SoC, or lent to the board's charge pump. The
// SBU pair is the port owner's own. Thread context: a call may wait for another one's I2C sequence.
#ifndef SM8750_USBSS_H
#define SM8750_USBSS_H
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
struct Sm8750UsbssState {
    uint8_t enable, select;   // UsbssSwitch.h kSwitchEnable and kSwitchSelect0
};
// Both return 0 or a negative errno: -ENODEV when the switch does not answer.
int sm8750_usbss_state(struct Sm8750UsbssState *state);
int sm8750_usbss_route_dpdm(bool pump);
#ifdef __cplusplus
}
#endif
#endif
