// SPDX-License-Identifier: BSD-2-Clause-Patent
// The stage-1 audio window uses the same 36-bit physical allocator, three
// 4K walk levels and Sm8750Wifi bank programmer. Only one data page is mapped.
#include "QupDma.h"
#include "KeyboardBoard.h"
#include "KeyboardUart.h"
#include "QupStream.h"
#include <Sm8750SmmuLock.h>
#include <IOKit/IOService.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IODeviceMemory.h>
namespace erhaikbdma {
namespace {
constexpr unsigned page=4096;
IOBufferMemoryDescriptor *memory;
IOMemoryMap *regs;
uintptr_t mmio;
uint8_t *payload;
Owner claim;
bool installed;
uint64_t retainedRoot;
unsigned rd(unsigned offset) {
    uint32_t value;
    asm volatile("ldr %w0,[%1]":"=r"(value):"r"(mmio+offset):"memory");
    return value;
}
void wr(unsigned offset,unsigned value) {
    asm volatile("str %w0,[%1]\n dsb sy"::"r"(value),"r"(mmio+offset):"memory");
}
template<bool invalidate>
void cache(void *data,unsigned size) {
    uint64_t ctr;
    asm volatile("mrs %0,ctr_el0":"=r"(ctr));
    uintptr_t line=4ull<<((ctr>>16)&15);
    for(uintptr_t i=uintptr_t(data)&~(line-1);i<uintptr_t(data)+size;i+=line) {
        if(invalidate)asm volatile("dc ivac,%0"::"r"(i):"memory");
        else asm volatile("dc cvac,%0"::"r"(i):"memory");
    }
    asm volatile("dsb sy":::"memory");
}
bool failure(IOService *owner,const char *message) {
    owner->setProperty("QupDmaPhase",message);
    return false;
}
void dropMemory(){
    if(memory){memory->complete();memory->release();memory=nullptr;payload=nullptr;}
}
}
bool prepare(IOService *owner) {
    if(installed){
        bool match=false;
        {
            Sm8750AppsSmmuGuard smmuGuard(0x4b424430u);
            if(!smmuGuard.held)return failure(owner,"apps SMMU lock timeout");
            const auto &p=claim.plan;
            match=rd(smrOffset(p.slot))==(0x80000000u|erhaiboard::wrapper_sid) &&
                  (rd(s2crOffset(p.slot))&0x300ffu)==p.bank &&
                  (rd(p.cb+kCbSctlr)&kSctlrRequired)==kSctlrRequired &&
                  rd(p.cb+kCbTtbr0Lo)==uint32_t(retainedRoot) &&
                  rd(p.cb+kCbTtbr0Hi)==ttbr0Hi(retainedRoot,p.bank);
        }
        if(!match)return failure(owner,"retained wrapper domain no longer matches");
        return true;
    }
    if(memory)return failure(owner,"incomplete domain switch, backing retained");
    if(!regs){
        auto *device=IODeviceMemory::withRange(erhaiboard::smmu,erhaiboard::smmu_size);
        regs=device?device->map(kIOMapAnywhere|kIOMapInhibitCache):nullptr;
        if(device)device->release();
        if(!regs)return failure(owner,"apps SMMU MMIO unavailable");
        mmio=regs->getVirtualAddress();
    }
    memory=IOBufferMemoryDescriptor::inTaskWithPhysicalMask(kernel_task,
        IOOptionBits(kIODirectionInOut)|IOOptionBits(kIOMemoryPhysicallyContiguous),4*page,0x0000000ffffff000ULL);
    if(!memory)return failure(owner,"DMA pages unavailable");
    if(memory->prepare()!=kIOReturnSuccess){memory->release();memory=nullptr;return failure(owner,"DMA prepare failed");}
    IOByteCount span=0;
    uint64_t pa=memory->getPhysicalSegment(0,&span,kIOMemoryMapperNone);
    auto *pt=static_cast<uint64_t *>(memory->getBytesNoCopy());
    if(!pt || !pa || pa%page || span<4*page || pa>((1ull<<36)-4*page)){
        dropMemory();return failure(owner,"DMA pages outside 36-bit physical range");
    }
    bzero(pt,4*page);payload=reinterpret_cast<uint8_t *>(pt)+3*page;
    pt[rxBus>>30]=tableDesc(pa+page);
    pt[512+((rxBus>>21)&511)]=tableDesc(pa+2*page);
    pt[1024+((rxBus>>12)&511)]=(pa+3*page)|kLeafRw|3;
    cache<false>(pt,4*page);
    char surveyLine[220]={}, domainLine[220]={};
    const char *error=nullptr;
    bool restored=false;
    {
        Sm8750AppsSmmuGuard smmuGuard(0x4b424430u);
        if(!smmuGuard.held)error="apps SMMU lock timeout";
        else {
            claim=survey(erhaiboard::wrapper_sid,erhaiboard::smmu_size,rd);
            auto &p=claim.plan;
            snprintf(surveyLine,sizeof(surveyLine),"sid=%#x groups=%u banks=%u slot=%u old-smr=%#x old-s2cr=%#x old-sctlr=%#x new-bank=%u",
                     erhaiboard::wrapper_sid,p.groups,p.banks,p.slot,claim.oldSmr,claim.oldS2cr,claim.oldControl,p.bank);
            if(p.error)error=p.error;
            else {
                const unsigned offsets[]={cba2rOffset(p.bank),cbarOffset(p.bank),p.cb+kCbTcr2,p.cb+kCbTcr,
                    p.cb+kCbTtbr0Lo,p.cb+kCbTtbr0Hi,p.cb+kCbTtbr1Lo,p.cb+kCbTtbr1Lo+4,p.cb+kCbContextIdr,
                    p.cb+kCbMair0,p.cb+kCbMair1,p.cb+kCbSctlr};
                constexpr unsigned fields=sizeof(offsets)/sizeof(*offsets);
                unsigned original[fields];
                for(unsigned i=0;i<fields;++i)original[i]=rd(offsets[i]);
                uint64_t end=erhaiuart::milliseconds()+100;
                bool routeTouched=false,smrTouched=false,slotChanged=false;
                auto program=[&](unsigned reg,unsigned value){
                    if(reg==s2crOffset(p.slot)) {
                        if(rd(smrOffset(p.slot))!=claim.oldSmr || rd(reg)!=claim.oldS2cr){slotChanged=true;return;}
                        routeTouched=true;
                    }
                    if(reg==smrOffset(p.slot)){
                        if(slotChanged || rd(reg)!=claim.oldSmr || rd(s2crOffset(p.slot))!=p.bank){slotChanged=true;return;}
                        smrTouched=true;
                    }
                    wr(reg,value);
                };
                error=apply(p,erhaiboard::wrapper_sid,pa,rd,program,[&]{return erhaiuart::milliseconds()>=end;});
                if(slotChanged)error="stream ownership changed before routing";
                if(error) {
                    // The UART has not seen an address yet. Unroute our own entry before restoring the idle bank.
                    unsigned smr=rd(smrOffset(p.slot)),route=rd(s2crOffset(p.slot));
                    if(!slotChanged && (smr==claim.oldSmr || smr==(0x80000000u|erhaiboard::wrapper_sid)) &&
                       (route==p.bank || route==claim.oldS2cr)) {
                        if(smrTouched && smr!=claim.oldSmr)wr(smrOffset(p.slot),claim.oldSmr);
                        if(routeTouched && route!=claim.oldS2cr)wr(s2crOffset(p.slot),claim.oldS2cr);
                        wr(kTlbiAllNsNh,~0u);wr(kTlbGSync,~0u);
                        end=erhaiuart::milliseconds()+100;
                        while((rd(kTlbGStatus)&1) && erhaiuart::milliseconds()<end){}
                        if(rd(smrOffset(p.slot))==claim.oldSmr && rd(s2crOffset(p.slot))==claim.oldS2cr && !(rd(kTlbGStatus)&1)){
                            wr(p.cb+kCbSctlr,0);
                            if(!(rd(p.cb+kCbSctlr)&kSctlrM)){
                                restored=true;
                                for(unsigned i=0;i<fields;++i){wr(offsets[i],original[i]);restored &= rd(offsets[i])==original[i];}
                            }
                        }
                    }
                } else {
                    snprintf(domainLine,sizeof(domainLine),"smr=%#x s2cr=%#x cb=%u sctlr=%#x table=%#llx page=%#llx rx=%#x tx=%#x",
                             rd(smrOffset(p.slot)),rd(s2crOffset(p.slot)),p.bank,rd(p.cb+kCbSctlr),
                             pa,pa+3*page,rxBus,txBus);
                }
            }
        }
    }
    if(surveyLine[0])owner->setProperty("QupDmaSurvey",surveyLine);
    if(error){
        if(restored || error==claim.plan.error || !strcmp(error,"apps SMMU lock timeout"))dropMemory();
        return failure(owner,error);
    }
    owner->setProperty("QupDmaDomain",domainLine);owner->setProperty("QupDmaPhase","wrapper domain ready");
    retainedRoot=pa;installed=true;
    return true;
}
void armRx(){cache<true>(payload,rxSize);}
void fetchRx(uint8_t *out,unsigned n){cache<true>(payload,rxSize);memcpy(out,payload,n);}
void putTx(const uint8_t *data,unsigned n){memcpy(payload+rxSize,data,n);cache<false>(payload+rxSize,n);}
void publishFault(IOService *owner){
    if(!installed)return;
    auto f=fault(claim.plan,rd);
    // FSR[10:9] is the descriptor format and FAR holds no fault until a fault bit is set.
    if(!(f.fsr&kFsrFaults))return;
    owner->setProperty("QupDmaFaultStatus",f.fsr,32);
    owner->setProperty("QupDmaFaultAddress",(uint64_t(f.farHi)<<32)|f.farLo,64);
}
}
