/* SPDX-License-Identifier: MIT */
#include "NativeAdrenoSmmuContext.h"
#include <IOKit/IOLib.h>

static bool validProgrammer(const NativeAdrenoSmmuProgrammer *p)
{
    return p && p->io && p->claim && p->program && p->route && p->verify && p->fault && p->disable;
}
IOReturn NativeAdrenoSmmuContext::prepare(uint64_t root,unsigned bank,unsigned asid,unsigned output_bits,unsigned input_bits)
{
    if(prepared_ || poisoned_)return kIOReturnBusy;
    /* ASID 0 is refused: ASID = bank + 1 keeps every bank's ASID unique while SCTLR.ASIDPNE does not stick (ARCHITECTURE 1.3 #3). */
    if(!root || (root&4095) || bank>63 || !asid || asid>0xffff || input_bits<32 || input_bits>48 || output_bits<32 || output_bits>48 ||
        root>=(UINT64_C(1)<<output_bits))return kIOReturnBadArgument;
    /* What the kit's encoder checks: the root is the whole pool, MAIR 0xff44 (NC, WB), the start level of input_bits. */
    tables_={input_bits,output_bits,root,1};
    root_={root,0xff44,1,0,4u-(input_bits-12u+8u)/9u,0};
    /* The adreno SMMU node is dma-coherent, so table walks are inner write-back (TCR IRGN/ORGN WBWA, SH IS). Terminate on a fault
     * (no stall) with HUPCF: a faulting transaction reads zeros or is dropped and the GPU does not hang (ARCHITECTURE 4.12.3). */
    config_=(ArmSmmu4KContextConfig){.lower=&tables_,.upper=nullptr,.lower_tables=&root_,.upper_tables=nullptr,.id0=0,.id2=0,
        .asid=asid,.coherent_walk=1,.stall_on_fault=0,.continue_after_fault=1};
    bank_=bank;prepared_=true;
    return kIOReturnSuccess;
}
IOReturn NativeAdrenoSmmuContext::setUpperGuard(uint64_t physical)
{
    if(!prepared_ || programmed_ || poisoned_)return kIOReturnNotReady;
    if((physical&4095) || (physical && physical>=(UINT64_C(1)<<tables_.output_bits)))return kIOReturnBadArgument;
    upper_guard_=physical;
    return kIOReturnSuccess;
}
IOReturn NativeAdrenoSmmuContext::program(const NativeAdrenoSmmuProgrammer *programmer,const ArmSmmu4KStream *streams,size_t count)
{
    if(!prepared_ || programmed_ || poisoned_ || !validProgrammer(programmer) || !streams || !count || count>MaxStreams)
        return kIOReturnBadArgument;
    for(size_t i=0;i<count;++i)
        for(size_t j=0;j<i;++j)
            if(streams[i].slot==streams[j].slot || streams[i].sid==streams[j].sid)return kIOReturnBadArgument;
    /* The kit encodes the image from the SMMU's actual IDs (S1TS, 4K granule, UBS/OAS); the programmer writes it. */
    ArmSmmu4KContextConfig actual=config_;
    actual.id0=programmer->id0;actual.id2=programmer->id2;
    ArmSmmu4KContextImage image;
    const ArmSmmu4KStatus encoded=ArmSmmu4KEncodeContext(&actual,&image);
    if(encoded!=ArmSmmu4KSuccess)return encoded==ArmSmmu4KUnsupported?kIOReturnUnsupported:kIOReturnBadArgument;
    programmer_=*programmer;config_.id0=programmer->id0;config_.id2=programmer->id2;
    for(size_t i=0;i<count;++i)streams_[i]=streams[i];
    stream_count_=count;
    report_={};
    /* From here a failure leaves every resource where it is: the board's release path faults what was claimed. */
    for(size_t i=0;i<count;++i) {
        const IOReturn claimed=programmer_.claim(programmer_.cookie,bank_,&streams_[i]);
        if(claimed!=kIOReturnSuccess) {poisoned_=true;return claimed;}
    }
    const uint64_t ttbr1=upper_guard_?(uint64_t(config_.asid)<<48|upper_guard_):0;
    const IOReturn status=programmer_.program(programmer_.cookie,bank_,&image,ttbr1,&report_);
    if(status!=kIOReturnSuccess) {poisoned_=true;return status;}
    if(!report_.context_offset) {poisoned_=true;return kIOReturnIOError;}
    programmed_=true;
    return kIOReturnSuccess;
}
IOReturn NativeAdrenoSmmuContext::attach()
{
    if(!programmed_ || attached_ || poisoned_)return kIOReturnBadArgument;
    for(size_t i=routed_;i<stream_count_;++i) {
        const IOReturn status=programmer_.route(programmer_.cookie,bank_,&streams_[i]);
        if(status!=kIOReturnSuccess) {poisoned_=true;return status;}
        routed_=i+1;
    }
    attached_=true;
    return kIOReturnSuccess;
}
IOReturn NativeAdrenoSmmuContext::addStream(const ArmSmmu4KStream &stream)
{
    if(!attached_ || poisoned_)return kIOReturnBadArgument;
    if(stream_count_>=MaxStreams)return kIOReturnNoResources;
    for(size_t i=0;i<stream_count_;++i)
        if(streams_[i].slot==stream.slot || streams_[i].sid==stream.sid)return kIOReturnBadArgument;
    streams_[stream_count_++]=stream;
    IOReturn status=programmer_.claim(programmer_.cookie,bank_,&stream);
    if(status==kIOReturnSuccess)status=programmer_.route(programmer_.cookie,bank_,&stream);
    if(status!=kIOReturnSuccess) {poisoned_=true;return status;}
    routed_=stream_count_;
    return kIOReturnSuccess;
}
NativeAdrenoSmmuBinding NativeAdrenoSmmuContext::binding()
{
    if(!attached_ || poisoned_)return {};
    return {&programmer_,&config_,bank_,report_.context_offset,streams_,stream_count_};
}
