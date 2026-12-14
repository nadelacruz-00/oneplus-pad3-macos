// SPDX-License-Identifier: BSD-2-Clause-Patent
// The 4K stage-1 geometry and bank programmer come from Sm8750Wifi/WifiSmmuWindow.h.
#pragma once
#include "../../../soc/wifi/Sm8750Wifi/WifiSmmuWindow.h"
namespace erhaikbdma {
using namespace sm8750wifi::iova;
struct Owner {
    Plan plan;
    unsigned oldSmr,oldS2cr,oldControl;
};
template<class Read>
Owner survey(unsigned sid,unsigned length,Read rd) {
    Owner o={};
    Plan &p=o.plan;
    const unsigned control=rd(0);
    if((control&1) || ((rd(kIdr0)&(1u<<8)) && (control&(1u<<3)))) {
        p.error="SMMU clients disabled or extended stream format active";return o;
    }
    p=plan(sid,length,rd);
    if(p.slot!=~0u && p.slot<p.groups) {
        o.oldSmr=rd(smrOffset(p.slot));o.oldS2cr=rd(s2crOffset(p.slot));
        unsigned bank=o.oldS2cr&255;
        if((o.oldSmr>>31) && ((o.oldS2cr>>16)&3)==0 && bank<p.banks)
            o.oldControl=rd((p.pages+bank)*4096+kCbSctlr);
    }
    if(p.error)return o;
    if(p.reuse && (((o.oldS2cr>>16)&3)==3 || (((o.oldS2cr>>16)&3)==0 &&
        ((o.oldS2cr&255)>=p.banks || (o.oldControl&kSctlrM))))) {
        p.error="wrapper SID has an active or unknown context";return o;
    }
    bool used[128]={};
    for(unsigned i=0;i<p.groups;++i) {
        unsigned s=rd(smrOffset(i));
        if(!(s>>31)) {
            // Other native allocators search from slot zero.
            if(!p.reuse)p.slot=i;
            continue;
        }
        unsigned route=rd(s2crOffset(i));
        if(((route>>16)&3)==0 && (route&255)<p.banks)used[route&255]=true;
    }
    o.oldSmr=rd(smrOffset(p.slot));o.oldS2cr=rd(s2crOffset(p.slot));
    const unsigned first=(rd(kIdr1)>>16)&255;
    // Stage-2-only banks start at zero. Audio allocates upwards, USB/Wi-Fi downwards.
    // Prefer the middle of the available stage-1 range and leave populated banks alone.
    if(first<p.banks)for(unsigned i=0;i<p.banks-first;++i){
        unsigned b=first+((p.banks-first)/2+i)%(p.banks-first);
        unsigned cb=(p.pages+b)*4096;
        if(used[b] || (rd(cb+kCbSctlr)&kSctlrM) || rd(cb+kCbTtbr0Lo) || rd(cb+kCbTtbr0Hi) ||
           rd(cb+kCbTtbr1Lo) || rd(cb+kCbTtbr1Lo+4))continue;
        p.bank=b;p.cb=cb;return o;
    }
    p.error="no unreferenced empty stage-1 bank";
    return o;
}
}
