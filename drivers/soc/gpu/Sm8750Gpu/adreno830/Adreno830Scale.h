/* SPDX-License-Identifier: MIT */
#ifndef ADRENO830_SCALE_H
#define ADRENO830_SCALE_H
#include "A830Regs.h"
#include "AdrenoPM4.h"
#include "GpuDevice.h"
#include "Sm8750GpuScale.h"
#include <IOKit/IOBufferMemoryDescriptor.h>

/* The source's part of A8XX_TPL1_A2D_SRC_TEXTURE_INFO, 0 for a format that is not drawn. Compressed pixels are SurfacePixels.h's; of plain
 * rows only half floats have red first. Of 'w40a' the ten bits are the top ones of sixteen, which the engine reads as their share of 65535:
 * from the code 512 on that is one below. */
inline uint32_t adreno830ScaleSource(const GpuScale &r)
{
    if(r.pixels.flagsBytesPerRow)return A8XX_FMT6_10_10_10_2_UNORM|A8XX_A2D_BUFFER_UBWC;
    switch(r.format) {
    case 0x42475241:return A8XX_FMT6_8_8_8_8_UNORM|A8XX_A2D_BUFFER_BGRA;       /* 'BGRA' */
    case 0x6c313072:                                                           /* 'l10r' */
    case 0x77333072:return A8XX_FMT6_10_10_10_2_UNORM|A8XX_A2D_BUFFER_BGRA;    /* 'w30r' */
    case 0x77343061:return A8XX_FMT6_16_16_16_16_UNORM|A8XX_A2D_BUFFER_BGRA;   /* 'w40a' */
    case 0x4c353635:return A8XX_FMT6_5_6_5_UNORM|A8XX_A2D_BUFFER_BGRA;         /* 'L565' */
    case 0x52476841:return A8XX_FMT6_16_16_16_16_FLOAT;                        /* 'RGhA' */
    default:return 0;
    }
}
/* What Turnip's vkCmdBlitImage with a linear filter gives the 2D engine (tu_clear_blit.cc: r2d_setup_common, r2d_src, r2d_dst, r2d_run). The
 * filter works on the encoded values, as the scaler of the panel's pipes does: the engine is told of no sRGB curve to undo. Returns the
 * number of words. */
enum : size_t {Adreno830ScaleWords=128};               /* room for all of it */
/* A destination other than the display's picture. fill: the rectangle gets black, in the format's units, instead of the source. */
struct Adreno830Output {
    SurfacePixels pixels;
    uint32_t format,black;
    bool fill,nearest;
};
inline size_t adreno830ScaleWords(const GpuScale &r,uint64_t from,uint64_t to,uint32_t *out,const Adreno830Output *output=nullptr)
{
    const SurfacePixels &in=r.pixels,made=output?output->pixels:gpuScalePixels(r.targetWidth,r.targetHeight);
    const uint32_t format=output?output->format:A8XX_FMT6_10_10_10_2_UNORM_DEST|A8XX_A2D_BUFFER_UBWC;
    const bool eight=(format&0xff)==A8XX_FMT6_8_8_8_8_UNORM;   /* a colour: as they are; any other format through half floats */
    const uint32_t control=A8XX_A2D_BLT_CNTL(format,eight?A8XX_R2D_UNORM8:A8XX_R2D_FLOAT16);
    size_t count=0;
    const auto packet=[&](auto header,uint32_t what,auto... words) {
        const uint32_t all[]={0,uint32_t(words)...};
        header(what,uint32_t(sizeof...(words)),&out[count]);
        for(size_t i=1;i<=sizeof...(words);++i)out[count+i]=all[i];
        count+=1+sizeof...(words);
    };
    const auto op=[&](uint32_t opcode,auto... payload) {packet(AdrenoPM4Type7,opcode,payload...);};
    const auto reg=[&](uint32_t first,auto... values) {packet(AdrenoPM4Type4,first,values...);};
    const auto flags=[&](uint32_t first,uint64_t base,const SurfacePixels &p) {
        const uint64_t at=p.flagsBytes?base+p.offset-p.flagsBytes:0;
        reg(first,at,at>>32,p.flagsBytesPerRow>>6|uint32_t(p.flagsBytes>>9)<<11);
    };
    const auto draw=[&](uint32_t how,const GpuScale::Box &box) {
        reg(A8XX_RB_A2D_BLT_CNTL,how);
        reg(A8XX_GRAS_A2D_BLT_CNTL,how);
        reg(A8XX_GRAS_A2D_DEST_TL,A8XX_REG_XY(box.x,box.y),A8XX_REG_XY(box.x+box.w-1,box.y+box.h-1));
        op(A8XX_PM4_CP_WAIT_FOR_IDLE);
        op(A8XX_PM4_CP_BLIT,A8XX_CP_BLIT_OP_SCALE);
        op(A8XX_PM4_CP_WAIT_FOR_IDLE);
    };
    op(A8XX_PM4_CP_THREAD_CONTROL,A8XX_CP_THREAD_SYNC|A8XX_CP_THREAD_BR);
    op(A8XX_PM4_CP_EVENT_WRITE7,A8XX_EVENT_CCU_CLEAN_COLOR);
    op(A8XX_PM4_CP_EVENT_WRITE7,A8XX_EVENT_CCU_INVALIDATE_COLOR);
    op(A8XX_PM4_CP_WAIT_FOR_IDLE);
    reg(A8XX_RB_CCU_CACHE_CNTL,A830_RB_CCU_CACHE_CNTL_SYSMEM);
    reg(A8XX_RB_A2D_PIXEL_CNTL,0);
    reg(A8XX_TPL1_A2D_BLT_CNTL,A8XX_TPL1_A2D_BLT_CNTL_TYPE(A8XX_TEX_2D));
    reg(A8XX_SP_A2D_OUTPUT_INFO,A8XX_SP_A2D_OUTPUT_INFO_VALUE(A8XX_OUTPUT_IFMT_2D_FLOAT,eight?A8XX_FMT6_8_8_8_8_UNORM:A8XX_FMT6_16_16_16_16_FLOAT));
    const uint64_t source=from+in.offset,target=to+made.offset;
    reg(A8XX_RB_A2D_DEST_BUFFER_INFO,format,target,target>>32,made.bytesPerRow>>6);
    flags(A8XX_RB_A2D_DEST_FLAG_BUFFER_BASE,to,made);
    if(output && output->fill) {
        reg(A8XX_RB_A2D_CLEAR_COLOR_DW0,output->black,output->black,output->black,eight?0xff:0x3c00);
        draw(control,r.destination);
    }else {
        if(!output && (uint32_t(r.destination.w)!=r.targetWidth || uint32_t(r.destination.h)!=r.targetHeight)) {
            reg(A8XX_RB_A2D_CLEAR_COLOR_DW0,0,0,0,0);
            draw(control,{0,0,int32_t(r.targetWidth),int32_t(r.targetHeight)});
        }
        const uint32_t filter=output && output->nearest?A8XX_A2D_SRC_NEAREST:A8XX_A2D_SRC_LINEAR;
        reg(A8XX_TPL1_A2D_SRC_TEXTURE_INFO,filter|adreno830ScaleSource(r),r.width|r.height<<15,source,source>>32,in.bytesPerRow<<3);
        flags(A8XX_TPL1_A2D_SRC_FLAG_BASE,from,in);
        const GpuScale::Box &s=r.source;
        reg(A8XX_GRAS_A2D_SRC_XMIN,s.x<<8,(s.x+s.w-1)<<8,s.y<<8,(s.y+s.h-1)<<8);
        draw(control&~A8XX_A2D_BLT_CNTL_SOLID,r.destination);
    }
    op(A8XX_PM4_CP_EVENT_WRITE7,A8XX_EVENT_CCU_CLEAN_COLOR);
    return count;
}

/* The one who scales is a client of the device like any program. Its jobs go to the desktop's ring, behind the compositor's. */
class Adreno830Scaler final {
    struct Target {IOBufferMemoryDescriptor *memory;GpuBoCreated bo;};
    enum : uint64_t {Jobs=32,JobBytes=Adreno830ScaleWords*4};          /* in line at a time, each with words of its own */
    GpuDevice *device_=nullptr;
    GpuConnection *connection_=nullptr;
    GpuQueueCreated queue_{};
    GpuBoCreated words_{};
    uint64_t last_=0;                                  /* the queue's value once the newest job is done */
    Target targets_[2]={};                             /* the display draws into two in turn */
    unsigned next_=0;

    /* The target's address for the GPU, whose pages it keeps while the display uses it. */
    IOReturn reach(IOBufferMemoryDescriptor *memory,uint64_t bytes,uint64_t *iova)
    {
        for(const Target &t:targets_)if(t.memory==memory) {*iova=t.bo.iova;return kIOReturnSuccess;}
        Target &t=targets_[next_];
        next_^=1;
        drop(t);
        const IOReturn status=device_->createBo(connection_,kernel_task,{reinterpret_cast<uint64_t>(memory->getBytesNoCopy()),bytes,GpuBoPages,0},&t.bo);
        if(status)return status;
        memory->retain();
        t.memory=memory;*iova=t.bo.iova;
        return kIOReturnSuccess;
    }
    void drop(Target &t)
    {
        if(!t.memory)return;
        device_->closeHandle(connection_,t.bo.handle);
        t.memory->release();
        t={};
    }
public:
    GpuConnection *connection() const {return connection_;}
    bool ready() const {return connection_;}
    /* The connection is the scaler's from here on: one of a render server. */
    IOReturn start(GpuDevice *device,GpuConnection *connection)
    {
        device_=device;connection_=connection;last_=0;
        IOReturn status=device->createQueue(connection,&queue_);
        if(!status)status=device->createBo(connection,kernel_task,{0,Jobs*JobBytes,GpuBoNew,GpuBoCached|GpuBoGpuReadOnly},&words_);
        if(status)stop();
        return status;
    }
    void stop()
    {
        if(!connection_)return;
        for(Target &t:targets_)drop(t);
        device_->close(connection_);
        device_->forget(connection_);
        connection_=nullptr;
    }
    /* surface: with a reference for the device, and its memory. Returns when the GPU is done: nobody but the CPU then has the words. */
    IOReturn draw(const GpuScale &r,void *surface,IOMemoryDescriptor *memory,uint64_t offset,uint64_t bytes)
    {
        GpuBoCreated source{};
        IOReturn status=device_->useSurface(connection_,surface,memory,offset,bytes,&source);
        if(status)return status;
        uint64_t target=0;
        /* Past the edge the sampler clamps, as every linear filter at a picture's border relies on. */
        status=adreno830ScaleSource(r) && r.source.in(r.width+(r.width&1),r.height) && r.destination.in(r.targetWidth,r.targetHeight) && gpuScaleBytes(r.pixels,r.height)<=bytes?
            reach(r.target,gpuScaleBytes(gpuScalePixels(r.targetWidth,r.targetHeight),r.targetHeight),&target):kIOReturnBadArgument;
        GpuBoCreated to{};to.iova=target;
        uint64_t job=0;
        if(!status)status=submit(r,source,to,nullptr,&job);
        device_->closeHandle(connection_,source.handle);   /* the job has the surface */
        return status?status:finish(job);
    }
    /* Whether submit() has words for one more job. */
    bool room() const {return !connection_ || last_-connection_->slots.load(queue_.value_slot)<Jobs;}
    /* A target without a handle is not a surface, whose users wait for each other. job: for finish(). */
    IOReturn submit(const GpuScale &r,const GpuBoCreated &source,const GpuBoCreated &target,const Adreno830Output *output,uint64_t *job)
    {
        const uint64_t at=last_%Jobs*JobBytes;
        const size_t words=adreno830ScaleWords(r,source.iova,target.iova,reinterpret_cast<uint32_t *>(words_.cpu+at),output);
        struct {GpuSubmit job;GpuIb ib;GpuSurfaceUse uses[2];} request={{queue_.handle,1,0,0,0},{words_.iova+at,uint32_t(words),GpuIbBegins},{}};
        uint16_t uses=0;
        if(source.handle)request.uses[uses++]={source.handle,GpuSurfaceRead,0};
        if(target.handle)request.uses[uses++]={target.handle,GpuSurfaceWrite,0};
        request.job.surfaces=uses;
        const IOReturn status=device_->submit(connection_,&request,sizeof request-(2-uses)*sizeof(GpuSurfaceUse),&last_);
        *job=last_;
        return status;
    }
    /* Until the GPU is done with the job. */
    IOReturn finish(uint64_t job)
    {
        const struct {GpuWait wait;GpuPoint point;} done={{UINT64_MAX,1,0},{queue_.handle,job}};
        const IOReturn status=device_->wait(connection_,&done,sizeof done);
        /* Skipped: it hung the GPU, or there was no memory for the surface. What is in line behind it is skipped with it. */
        return !status && connection_->slots.load(queue_.fault_slot)>=job?kIOReturnIOError:status;
    }
};
#endif
