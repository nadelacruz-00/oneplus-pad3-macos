// SPDX-License-Identifier: BSD-2-Clause-Patent
// Sm8750Usbss.h and the port's own routeAux: UsbssSwitch.h's sequences on the switch's software I2C bus, one at a time.
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <Sm8750TlmmPins.h>
#include <Sm8750Usbss.h>
#include "ErhaiUsbHostBoard.h"
#include "Usbss.h"

namespace {

using namespace sm8750usbss;

sm8750tlmm::I2cBus gBus;
IOLock *gLock;

// regmap's paged range (no cache): the selector is read before each access and written when it differs.
int page(uint16_t reg)
{
    uint8_t now = 0;
    const int ret = gBus.read(erhaiusb::usbssAddress, kPageSelect, &now, 1);
    if (ret || now == uint8_t(reg >> 8)) return ret;
    const uint8_t tx[] = {kPageSelect, uint8_t(reg >> 8)};
    return gBus.write(erhaiusb::usbssAddress, tx, sizeof tx);
}

int readReg(void *, uint16_t reg, uint8_t *value)
{
    const int ret = page(reg);
    return ret ? ret : gBus.read(erhaiusb::usbssAddress, uint8_t(reg), value, 1);
}

int writeReg(void *, uint16_t reg, uint8_t value)
{
    const int ret = page(reg);
    const uint8_t tx[] = {uint8_t(reg), value};
    return ret ? ret : gBus.write(erhaiusb::usbssAddress, tx, sizeof tx);
}

constexpr UsbssIo kIo = {nullptr, readReg, writeReg};

// The first call, from whichever driver starts first, makes the lock and takes the pins.
template <class Sequence>
int run(Sequence sequence)
{
    IOLock *lock = __atomic_load_n(&gLock, __ATOMIC_ACQUIRE);
    if (!lock) {
        IOLock *const made = IOLockAlloc();
        if (!made) return kErrNoDev;
        if (__atomic_compare_exchange_n(&gLock, &lock, made, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) lock = made;
        else IOLockFree(made);
    }
    IOLockLock(lock);
    // i2c3 has no clock-frequency in the device tree: the Linux GENI driver runs it at 100 kHz.
    if (!gBus.taken && gBus.map(sm8750irq::tlmm::kBase, erhaiusb::usbssPins))
        gBus.take(sm8750tlmm::i2cTiming(sm8750i2c::kStandardModeNs));
    const int ret = gBus.taken ? sequence() : kErrNoDev;
    IOLockUnlock(lock);
    return ret;
}

}  // namespace

int sm8750_usbss_state(Sm8750UsbssState *state)
{
    return run([=] {
        const int ret = readReg(nullptr, kSwitchEnable, &state->enable);
        return ret ? ret : readReg(nullptr, kSwitchSelect0, &state->select);
    });
}

int sm8750_usbss_route_dpdm(bool pump)
{
    return run([=] { return routeDpdm(kIo, pump); });
}

int sm8750usbhost::routeSbu(Aux aux)
{
    return run([=] { return routeAux(kIo, aux); });
}
