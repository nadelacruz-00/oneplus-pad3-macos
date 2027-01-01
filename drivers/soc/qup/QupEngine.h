// SPDX-License-Identifier: BSD-2-Clause-Patent
// What the drivers of the QUPs' serial engines share: the registers, the clock votes and source rates, and how a command and a DMA end.
// The clocks follow gcc-sm8750.c, the rest qcom-geni-se.c, in Linux 658c139dd9f3f51acd019545febb65f7a7956be2.
#pragma once
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>
#include "GeniDma.h"
#include "../../common/geni/GeniSerial.h"

extern "C" volatile uint32_t sm8750_gcc_vote_owner;

namespace geni {

struct Region {
    IOMemoryMap *map; uintptr_t va;
    bool open(uint64_t addr,unsigned bytes) {
        if(va) return true;
        IODeviceMemory *mem=IODeviceMemory::withRange(addr,bytes);
        map=mem?mem->map(kIOMapAnywhere|kIOMapInhibitCache):nullptr;
        if(mem) mem->release();
        va=map?map->getVirtualAddress():0;
        return va!=0;
    }
    uint32_t get(unsigned offset) const {
        uint32_t v; asm volatile("ldr %w0, [%1]":"=r"(v):"r"(va+offset):"memory");return v;
    }
    void set(unsigned offset,uint32_t v) {
        asm volatile("str %w0, [%1]\n dsb sy"::"r"(v),"r"(va+offset):"memory");
    }
};

inline uint64_t micros() {uint64_t ns;absolutetime_to_nanoseconds(mach_absolute_time(),&ns);return ns/1000;}

// An engine's clock and those of its wrapper, which all the wrapper's engines share.
struct Votes {
    unsigned reg, wrapper, engine, engines;   // bits of reg: the wrapper's, this engine's and every engine's of the wrapper
    unsigned added;   // those of ours that were not there before
    bool set(Region &gcc,bool on) {
        const uint64_t end=micros()+50000;
        for(;;) {
            uint32_t old=0;
            if(__atomic_compare_exchange_n(&sm8750_gcc_vote_owner,&old,0x454b4244,0,__ATOMIC_ACQUIRE,__ATOMIC_RELAXED))break;
            if(micros()>=end)return false;
            IODelay(10);
        }
        const uint32_t all=wrapper|engine, value=gcc.get(reg);
        uint32_t next=value;
        if(on) {
            added|=all&~value; next|=all;
        } else {
            next &= ~(added&engine);
            if(!(next&engines))next &= ~(added&wrapper);
            added&=next;
        }
        gcc.set(reg,next);
        bool ok=(gcc.get(reg)&all)==(next&all);
        __atomic_store_n(&sm8750_gcc_vote_owner,0,__ATOMIC_RELEASE);
        return ok;
    }
};

// The wrapper's m-ahb and s-ahb, which may rest gated by the hardware, its core and core2x, and the engine's.
inline bool branchesOn(const Region &gcc,const unsigned (&branches)[5],unsigned &off) {
    const uint64_t end=micros()+2000;
    for(unsigned i=0;i<5;++i)
        for(;;) {
            const unsigned cbcr=gcc.get(off=branches[i]);
            if(!(cbcr>>31) || (i<2 && (cbcr&2)))break;
            if(micros()>=end)return false;
        }
    return true;
}

inline unsigned sourceRate(unsigned cfg,unsigned m,unsigned negN) {
    const unsigned parent=(cfg>>8)&7, div=cfg&31;
    uint64_t hz=parent==0?19200000:parent==1?600000000:parent==6?300000000:0;
    if(div) hz=hz*2/(1+div);
    if((cfg>>12)&3) {
        const unsigned num=m&0xffff,den=(~negN&0xffff)+num;
        hz=den?hz*num/den:0;
    }
    return hz;
}
// The eight rates the engine itself chooses from (its clock's DFS). False: its clock has one, set in the RCG.
inline bool sourceRates(const Region &gcc,unsigned rcg,unsigned (&rates)[8]) {
    if(!(gcc.get(rcg+0x14)&1))return false;
    for(unsigned i=0;i<8;++i)rates[i]=sourceRate(gcc.get(rcg+0x1c+4*i),gcc.get(rcg+0x5c+4*i),gcc.get(rcg+0x9c+4*i));
    return true;
}

inline bool waitBit(Region &se,unsigned reg,unsigned mask,unsigned us) {
    uint64_t end=micros()+us;
    do {if(se.get(reg)&mask)return true;} while(micros()<end);
    return false;
}
inline bool cancel(Region &se,unsigned active,unsigned ctl,unsigned status,unsigned clear) {
    if(!(se.get(kGeniStatus)&active))return true;
    se.set(ctl,kCmdCancel);
    waitBit(se,status,kIrqCmdCancel,1000);
    if(se.get(kGeniStatus)&active) {
        se.set(ctl,kCmdAbort);
        const uint64_t end=micros()+1000;
        while((se.get(kGeniStatus)&active) && micros()<end){}
    }
    se.set(clear,se.get(status));
    return !(se.get(kGeniStatus)&active);
}
inline bool resetDma(Region &se,bool tx) {
    unsigned status=tx?kDmaTxIrqStat:kDmaRxIrqStat, clear=tx?kDmaTxIrqClr:kDmaRxIrqClr;
    se.set(clear,kDmaResetDone);
    se.set(tx?kDmaTxReset:kDmaRxReset,1);
    if(!waitBit(se,status,kDmaResetDone,20000))return false;
    se.set(clear,se.get(status));
    return !(se.get(kDmaDebug)&(tx?kDmaTxActive:kDmaRxActive));
}

}  // namespace geni
