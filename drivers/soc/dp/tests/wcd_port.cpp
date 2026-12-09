// SPDX-License-Identifier: GPL-2.0-only
#include "DpPort.h"
#include <assert.h>
#include <stdio.h>
using namespace sm8750dp;
int main() {
    for (unsigned orientation=0;orientation<2;++orientation) for (unsigned pin=3;pin<=6;++pin) {
        bool usb=pin==4||pin==6;
        auto p=wcdPlan(true,usb,orientation); uint8_t regs[0x500]={};
        for (unsigned j=0;j<p.count;++j) { auto r=p.registers[j]; regs[r.address]=(regs[r.address]&~r.mask)|r.value; }
        assert(regs[0x403]==(usb?0xf8:0xe0));
        assert(regs[0x404]==((usb?0x14:0)|(orientation?0x80:0x40)));
        assert(wcdMatches(p,[&](unsigned a,uint8_t &v){ v=regs[a]; return true; }));
        regs[0x404]^=0x80;
        assert(!wcdMatches(p,[&](unsigned a,uint8_t &v){ v=regs[a]; return true; }));
        PortState s; PortEvent e; e.valid=true;e.dp=true;e.mux=usb?kMuxUsb3Dp:kMuxDp4;
        e.pin=pin;e.orientation=orientation;e.hpd=true;
        assert(portStep(s,e).changes & kChHpdUp);
        auto plan=plugPlan(s); assert(plan.drive && plan.lanes==(usb?2:4));
        e.irq=true;assert(portStep(s,e).changes & kChIrqHpd);
        e.mux=kMuxNone;e.dp=false;assert(portStep(s,e).changes & kChHpdDown);
    }
    assert(!wcdPlan(true,true,2).valid);
    puts("WCD9390 orientation, mux readback and HPD: PASS");
}
