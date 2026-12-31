// SPDX-License-Identifier: BSD-2-Clause-Patent
// Board routing: linux-sm8750 658c139dd9f3f51acd019545febb65f7a7956be2,
// sm8750-erhai.dts, lpass-{va,tx,rx}-macro.c and the WCD9390 TX SoundWire DAI.
#include <IOKit/IOService.h>
#include "CaptureHardware.h"
#include "Wcd9390.h"
#include "ErhaiMicBoard.h"
#include "Sm8750SpmiObserver.h"

extern "C" int erhai_adsp_vrm_enable(const char *resource, uint32_t millivolts);

namespace erhai {
namespace {
SoundWire txBus,rxBus;
Mmio lpi,resetPin,txMacro,rxMacro,vaMacro;
bool railsOn, resetReleased, codecPrepared, clocksOn, controlsTouched, portTouched, decimatorsOn, online;
unsigned starts,stops;

struct Gate {
    Mmio *region;
    unsigned offset, mask;
    unsigned before = 0;
};
Gate gates[]={
    {&vaMacro,0,1}, {&vaMacro,4,3}, {&vaMacro,0x80,2}, {&vaMacro,0xd0,0xee},
    {&vaMacro,0xd4,0xee}, {&vaMacro,0xd8,0xee}, {&vaMacro,8,3},
    {&txMacro,0x90,1}, {&txMacro,0,1}, {&txMacro,4,1}, {&txMacro,8,3},
    {&rxMacro,0x100,3}, {&rxMacro,0x104,3}, {&rxMacro,0x108,3}
};
void bits(Mmio &m,unsigned at,unsigned mask,unsigned value) {
    m.write(at,(m.read(at)&~mask)|(value&mask));
}
bool openRegion(Mmio &r,unsigned addr,unsigned bytes) {
    return r.base || r.open(addr,bytes);
}
bool mapRegisters() {
    return openRegion(resetPin,micboard::tlmm+micboard::reset_pin*0x1000,0x1000) &&
           openRegion(lpi,micboard::lpi,0x20000) &&
           openRegion(vaMacro,micboard::va_macro,0x2000) &&
           openRegion(txMacro,micboard::tx_macro,0x1000) &&
           openRegion(rxMacro,micboard::rx_macro,0x1000) &&
           openRegion(txBus.master,micboard::tx_master,0x10000) &&
           openRegion(rxBus.master,micboard::rx_master,0x10000);
}
bool pin(unsigned n,bool data) {
    // LPASS GPIO's own slew[12:11], function 1, 2 mA, bus keeper on data pins.
    constexpr unsigned mask=(3u<<11)|0x3ff;
    const unsigned value=(1u<<11)|(1u<<2)|(data?2u:0u);
    bits(lpi,n*0x1000,mask,value);
    return (lpi.read(n*0x1000)&mask)==value;
}
bool pins() {
    if (!pin(micboard::tx_clock_pin,false) || !pin(micboard::rx_clock_pin,false)) return false;
    for (unsigned n:micboard::tx_data_pins) if (!pin(n,true)) return false;
    for (unsigned n:micboard::rx_data_pins) if (!pin(n,true)) return false;
    return true;
}
void startBusClock(Mmio &m,unsigned reg) {
    bits(m,reg,2,2);
    bits(m,reg,1,1);
    bits(m,reg,2,0);
}
void enableClocks() {
    for (auto &g:gates) g.before=g.region->read(g.offset)&g.mask;
    clocksOn=true;
    bits(vaMacro,0,1,1);
    bits(vaMacro,4,3,3);
    bits(vaMacro,4,3,1);
    bits(vaMacro,0x80,2,2);
    for (unsigned reg=0xd0; reg<=0xd8; reg+=4) bits(vaMacro,reg,0xee,0xcc);
    startBusClock(vaMacro,8);
    bits(txMacro,0x90,1,1);
    bits(txMacro,0,1,1);
    bits(txMacro,4,1,1);
    startBusClock(txMacro,8);
    bits(rxMacro,0x100,3,3);
    bits(rxMacro,0x104,3,1);
    startBusClock(rxMacro,0x108);
}
void restoreClocks() {
    for (unsigned i=sizeof(gates)/sizeof(gates[0]);i>0;--i) {
        const auto &g=gates[i-1];
        bits(*g.region,g.offset,g.mask,g.before);
    }
    clocksOn=false;
}
void hpf(unsigned reg,unsigned value) {
    bits(txMacro,reg+4,0x60,value<<5);
    bits(txMacro,reg+0x18,3,2);
    bits(txMacro,reg+0x18,3,1);
}
bool enableDecimators() {
    decimatorsOn=true;
    for (auto p:micboard::paths) {
        const unsigned reg=0x400+0x80*p.dec, mux=0x100+8*p.dec;
        bits(txMacro,mux,15,p.adc);
        bits(txMacro,mux+4,3,1);
        bits(txMacro,reg+4,6,0); // ADC_DEFAULT
        bits(txMacro,reg,0x3f,0x34); // 48 kHz, muted, clock enabled
        hpf(reg,2);
    }
    // Fixed Linux AMIC startup: the high-pass zero gate precedes gain by 6 ms.
    IOSleep(6);
    for (auto p:micboard::paths) txMacro.write(0x40c+0x80*p.dec,micboard::decimator_gain_db);
    IOSleep(94);
    for (auto p:micboard::paths) bits(txMacro,0x400+0x80*p.dec,16,0);
    // Restore the UCM 75 Hz cutoff 300 ms after analog path enable.
    IOSleep(200);
    for (auto p:micboard::paths) {
        const unsigned reg=0x400+0x80*p.dec, mux=0x100+8*p.dec;
        hpf(reg,1);
        if ((txMacro.read(reg)&0x3f)!=0x24 || (txMacro.read(mux)&15)!=p.adc ||
            (txMacro.read(mux+4)&3)!=1 || (txMacro.read(reg+4)&0x60)!=0x20 ||
            (txMacro.read(reg+12)&255)!=micboard::decimator_gain_db) return false;
    }
    return true;
}
void disableDecimators() {
    for (auto p:micboard::paths) {
        const unsigned reg=0x400+0x80*p.dec, mux=0x100+8*p.dec;
        bits(txMacro,reg,16,16);
        bits(txMacro,reg,32,0);
        bits(txMacro,mux,15,0);
        bits(txMacro,mux+4,3,0);
        bits(txMacro,reg,16,0);
    }
    decimatorsOn=false;
}
void reportBus(IOService *s,SoundWire &bus,bool tx) {
    s->setProperty(tx?"CaptureTxMasterVersion":"CaptureRxMasterVersion",bus.version,32);
    s->setProperty(tx?"CaptureTxSlaveID":"CaptureRxSlaveID",bus.identifier,64);
    s->setProperty(tx?"CaptureTxDeviceNumber":"CaptureRxDeviceNumber",bus.slave,32);
    s->setProperty(tx?"CaptureTxLinkStatus":"CaptureRxLinkStatus",bus.master.read(0x5064),32);
    s->setProperty(tx?"CaptureTxSlaveStatus":"CaptureRxSlaveStatus",bus.master.read(0x1090),32);
}
unsigned observeCodecLdos(uint32_t *levels) {
    if (!levels) return 0;
    Mmio maps[3] = {};
    unsigned valid = 0;
    if (maps[0].open(sm8750spmi::kSpmiCore, sm8750spmi::kSpmiCoreBytes) &&
        maps[1].open(sm8750spmi::kSpmiCnfg, sm8750spmi::kSpmiCnfgBytes) &&
        maps[2].open(sm8750spmi::kSpmiObsv, sm8750spmi::kSpmiObsvBytes)) {
        sm8750spmi::Io io = {maps,
            [](void *p, sm8750spmi::Window w, uint32_t off) { return static_cast<Mmio *>(p)[unsigned(w)].read(off); },
            [](void *p, sm8750spmi::Window w, uint32_t off, uint32_t v) { static_cast<Mmio *>(p)[unsigned(w)].write(off, v); },
            [](void *, unsigned us) { IODelay(us); }};
        const auto arb = sm8750spmi::spmiArbiter(io);
        for (unsigned i = 0; arb.v7 && i < sizeof(micboard::ldo_ppids) / sizeof(*micboard::ldo_ppids); ++i) {
            const unsigned rail = i / 2;
            if (valid & (1u << rail)) continue;
            const auto apid = sm8750spmi::spmiFindApid(io, arb, micboard::ldo_ppids[i]).apid;
            uint8_t type, mv[2], enable, status;
            auto read = [&](uint8_t reg, uint8_t *dest, unsigned n) {
                return sm8750spmi::spmiReadOnce(io, apid, reg, dest, n) == sm8750spmi::ReadResult::ok;
            };
            if (!read(4, &type, 1) || type != 4 || !read(0x40, mv, 2) ||
                !read(0x46, &enable, 1) || !read(0x08, &status, 1)) continue;
            levels[rail] = (uint32_t(status) << 24) | (uint32_t(enable) << 16) | (uint32_t(mv[1]) << 8) | mv[0];
            valid |= 1u << rail;
        }
    }
    for (auto &w : maps) w.close();
    return valid;
}
int fail(IOService *s,const char *phase,int error=-5) {
    s->setProperty("CaptureHardwarePhase",phase);
    s->setProperty("CaptureLastRegister",txBus.lastRegister,32);
    s->setProperty("CaptureLastSoundWireIRQ",txBus.lastIrq,32);
    s->setProperty("CaptureLastRegisterValue",txBus.lastResponse,32);
    return error;
}
}
int captureHardwareOn(void *owner) {
    auto *s=static_cast<IOService *>(owner);
    if (online) return 0;
    if (clocksOn) return -16;
    if (!mapRegisters()) return fail(s,"register mapping failed");
    if (!railsOn) {
        unsigned votes = 0;
        int rc = 0;
        for (unsigned i = 0; !rc && i < sizeof(micboard::supply_names) / sizeof(*micboard::supply_names); ++i) {
            rc = erhai_adsp_vrm_enable(micboard::supply_names[i], micboard::supply_mv[i]);
            if (!rc) votes |= 1u << i;
        }
        s->setProperty("CaptureSupplyVotes", votes, 32);
        if (rc) return fail(s, "codec supply vote failed", rc);
        uint32_t observed[2] = {};
        const unsigned valid = observeCodecLdos(observed);
        s->setProperty("CaptureLdoReadMask", valid, 32);
        s->setProperty("CaptureLdo15B", observed[0], 32);
        s->setProperty("CaptureLdo2I", observed[1], 32);
        railsOn = true;
    }
    if (!resetReleased) {
        bits(resetPin,4,2,0);
        bits(resetPin,0,0x3ff,(1u<<9)|(2u<<6)); // GPIO output, 6 mA
        IODelay(20);
        bits(resetPin,4,2,2);
        IODelay(20);
        resetReleased=true;
    }
    if (!pins()) return fail(s,"SoundWire pin configuration failed");
    enableClocks();
    bool txAttached=txBus.start(micboard::tx_uid);
    reportBus(s,txBus,true);
    bool rxAttached=rxBus.start(micboard::rx_uid);
    reportBus(s,rxBus,false);
    if (!txAttached) return fail(s,"TX slave enumeration failed");
    uint8_t chip, status, efuse;
    if (!txBus.read(0x3402,chip) || !txBus.read(0x30ef,status) || !txBus.read(0x34b0,efuse))
        return fail(s,"WCD chip identification failed");
    s->setProperty("CaptureWcdChipID1",chip,32);
    s->setProperty("CaptureWcdEarStatus",status,32);
    s->setProperty("CaptureWcdVariant",(efuse>>1)&15,32);
    if (!rxAttached) return fail(s,"RX slave enumeration failed");
    uint8_t analogBias;
    if (!txBus.read(0x3001,analogBias)) return fail(s,"WCD analog bias read failed");
    if (!codecPrepared || !(analogBias&0x80)) {
        if (!prepareWcd(txBus)) return fail(s,"WCD analog bias initialization failed");
        codecPrepared=true;
    }
    controlsTouched=true;
    if (!setWcdCapture(txBus,true)) return fail(s,"WCD analog route failed");
    portTouched=true;
    if (!txBus.stream(true)) return fail(s,"SoundWire capture port failed");
    if (!enableDecimators()) return fail(s,"LPASS decimator readback failed");
    online=true;
    s->setProperty("CaptureHardwareStarts",++starts,32);
    s->setProperty("CaptureHardwarePhase","ADC1/ADC4 and DEC0/DEC1 active");
    return 0;
}
int captureHardwareOff(void *owner) {
    auto *s=static_cast<IOService *>(owner);
    if (!clocksOn) return 0;
    // What the bus refuses is reported; the rest still goes down, so that the next start finds nothing half on.
    int rc=0;
    if (decimatorsOn) disableDecimators();
    if (portTouched && !txBus.stream(false)) rc=fail(s,"SoundWire port disable failed");
    if (controlsTouched && !setWcdCapture(txBus,false)) rc=fail(s,"WCD analog disable failed");
    portTouched=controlsTouched=false;
    if ((txBus.version>>24)==2) txBus.master.write(0x5004,0);
    if ((rxBus.version>>24)==2) rxBus.master.write(0x5004,0);
    restoreClocks();
    if (online) {
        online=false;
        s->setProperty("CaptureHardwareStops",++stops,32);
        if (!rc) s->setProperty("CaptureHardwarePhase","idle");
    }
    return rc;
}
}
