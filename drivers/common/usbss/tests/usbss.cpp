// SPDX-License-Identifier: BSD-2-Clause-Patent
// The two halves of the WCD939x-USBSS switch, from every state the other half can leave: each does its own route and moves no bit of the
// other's, whatever I2C write fails.
#include <cstdio>
#include <cstdlib>
#include <map>
#include <utility>
#include <vector>
#include "UsbssSwitch.h"

using namespace sm8750usbss;

#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); std::abort(); } } while (0)

struct Switch {
    std::map<uint16_t, uint8_t> regs{{kSwitchEnable, kSwitchDpdmOn}, {kSwitchSelect0, kSelectSoc}, {kSwitchSelect1, 0xff}, {kUsbSsCntl, 0x1d},
                                     {kRegSbu1, 0xa0}, {kRegSbu2, 0x50}, {kRegDpCtrl0, 0x13}, {kRegDpCtrl1, 0xb2}};
    std::vector<std::pair<uint16_t, uint8_t>> writes;
    size_t failAt = ~size_t(0);

    UsbssIo io()
    {
        return {this,
                [](void *ctx, uint16_t reg, uint8_t *value) {
                    *value = static_cast<Switch *>(ctx)->regs.at(reg);
                    return 0;
                },
                [](void *ctx, uint16_t reg, uint8_t value) {
                    auto &s = *static_cast<Switch *>(ctx);
                    if (s.writes.size() == s.failAt) return -5;
                    s.writes.push_back({reg, value});
                    s.regs.at(reg) = value;
                    return 0;
                }};
    }
    uint8_t dpdm() { return uint8_t((regs[kSwitchEnable] & kSwitchDpdmMask) << 1 | (regs[kSwitchSelect0] & kSelectDpdmMask) >> 2); }
    uint8_t sbu() { return uint8_t((regs[kSwitchEnable] & kSwitchDpAux) | (regs[kSwitchSelect0] & kSelectSbuMask) >> 6); }
    bool on(Aux aux) { return sbu() == (aux == Aux::off ? 0 : kSwitchDpAux | uint8_t(aux) >> 6); }
};

int main()
{
    constexpr Aux kAll[] = {Aux::off, Aux::normal, Aux::reverse};
    for (const bool pump : {false, true})
        for (const Aux from : kAll)
            for (const Aux to : kAll) {
                Switch s;
                CHECK(!routeDpdm(s.io(), pump) && !routeAux(s.io(), from) && s.on(from));
                CHECK(isPumpRouted(s.regs[kSwitchEnable], s.regs[kSwitchSelect0]) == pump);
                const uint8_t dpdm = s.dpdm();
                const Switch before = s;

                // AUX moves with D+/D- where they are, open while the pair turns over.
                s.writes.clear();
                CHECK(!routeAux(s.io(), to) && s.on(to) && s.dpdm() == dpdm && s.writes.empty() == (from == to));
                for (const auto &[reg, value] : s.writes)
                    if (reg == kSwitchSelect0) CHECK((value & kSelectDpdmMask) == (before.regs.at(reg) & kSelectDpdmMask));
                if (to != Aux::off)
                    CHECK(s.regs[kSwitchSelect1] == 0xfe && s.regs[kRegSbu1] == 0xa8 && s.regs[kRegSbu2] == 0x58 &&
                          s.regs[kRegDpCtrl0] == 0xf3 && s.regs[kRegDpCtrl1] == 0xb5);
                const size_t count = s.writes.size();
                for (size_t at = 0; at < count; ++at) {
                    Switch f = before;
                    f.writes.clear();
                    f.failAt = at;
                    CHECK(routeAux(f.io(), to) == -5 && f.dpdm() == dpdm);
                    f.failAt = ~size_t(0);
                    CHECK(!routeAux(f.io(), to) && f.on(to) && f.dpdm() == dpdm);   // the next pass
                }

                // D+/D- move with AUX where it is.
                for (const bool next : {false, true}) {
                    Switch d = before;
                    d.writes.clear();
                    CHECK(!routeDpdm(d.io(), next) && d.on(from) && d.regs[kUsbSsCntl] == kUsbSsUsbModeFull);
                    CHECK(isPumpRouted(d.regs[kSwitchEnable], d.regs[kSwitchSelect0]) == next);
                    CHECK(d.writes.size() == 4 && d.writes[0].first == kSwitchEnable && !(d.writes[0].second & kSwitchDpdmMask));
                    for (size_t at = 0; at < 4; ++at) {
                        Switch f = before;
                        f.writes.clear();
                        f.failAt = at;
                        CHECK(routeDpdm(f.io(), next) == -5 && f.on(from));
                    }
                }
            }
    std::puts("usbss: ok");
}
