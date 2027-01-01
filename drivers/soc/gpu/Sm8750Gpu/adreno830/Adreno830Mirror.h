/* SPDX-License-Identifier: MIT */
#pragma once
#include "Adreno830Scale.h"

/* macOS 26C91 IOSurfaceAcceleratorTransformSurface, prepareTransformRectangles and prepareTransformBuffersAndOptions.
 * The source is in 16.16 pixels, the destination in whole pixels. An absent rectangle is all zeros. */
struct MirrorRequest {
    uint32_t source,destination;
    uint64_t callback,context,info,options,from[4];
    uint32_t width,height;
    uint64_t swap[2];
    uint32_t to[4],targetWidth,targetHeight;
    struct Event {uint32_t port,pad;uint64_t wait,signal;} events[2];      /* of the source and of the destination */
    uint8_t extra[0xcc-0xa8];
    uint16_t alpha,red,green,blue;                                         /* of a write-only request */
    uint8_t more[0x110-0xd4];
    /* prepareTransformBuffersAndOptions (26C91) clears both type words of each 0x28 byte entry. */
    struct Color {uint32_t type,data[4],second,more[4];} colors[4];
};
static_assert(sizeof(MirrorRequest)==0x1b0 && __builtin_offsetof(MirrorRequest,from)==0x28 &&
              __builtin_offsetof(MirrorRequest,to)==0x60 && __builtin_offsetof(MirrorRequest,events)==0x78 &&
              __builtin_offsetof(MirrorRequest,alpha)==0xcc && __builtin_offsetof(MirrorRequest,colors)==0x110);

enum : uint64_t {
    MirrorNearest=1ull<<7,
    MirrorWriteOnly=1ull<<49,                          /* the border around a picture of another shape: black, the source is not read */
    /* What every request has besides and changes no pixel here: OptOutBlitClip, the bit of a transform, DitherControl 1,
     * NoCoalesceAsyncIOFenceWrites and DestinationSurfaceDisplayBound. */
    MirrorOther=1ull<<8|1ull<<12|1ull<<13|1ull<<52|1ull<<53,
};

struct MirrorSurface {
    OSObject *object;
    IOMemoryDescriptor *memory;
    uint64_t offset,bytes;
    SurfacePixels pixels;
    uint32_t format;

    bool fits(uint32_t width,uint32_t height) const
    {
        /* Limit the pitch to one full 14-bit row of RGhA. A830Regs.h: 64-byte base and pitch, UBWC flags on pages. */
        if(!object || !width || !height || !memory || !bytes || bytes>GpuMemoryMaxBytes || offset>memory->getLength() || bytes>memory->getLength()-offset ||
           pixels.offset>=bytes || pixels.bytesPerRow<uint64_t(width)*pixels.bytesPerPixel ||
           pixels.bytesPerRow>16384*8 || ((offset+pixels.offset)|pixels.bytesPerRow)&63)return false;
        if(pixels.flagsBytes && offset%GpuPageSize)return false;
        return gpuScaleBytes(pixels,height)<=bytes;
    }
};

struct MirrorJob {
    MirrorRequest q;
    GpuScale r;
    MirrorSurface from,to;
    Adreno830Output output;
    OSObject *events[2];
    bool sent;                                                             /* to the GPU, as job, unless status is an error */
    IOReturn status;
    uint64_t job;
    uint64_t reference[8];                                                 /* OSAsyncReference64: whom to tell when it is done */
    MirrorJob *next;
};

/* What is asked, in r's words: nullptr, or why it is refused. */
inline const char *mirrorGeometry(MirrorJob &j)
{
    const MirrorRequest &q=j.q;
    GpuScale &r=j.r;
    j.output.fill=q.options&MirrorWriteOnly;
    j.output.nearest=q.options&MirrorNearest;
    if(q.options&~(MirrorNearest|MirrorWriteOnly|MirrorOther) || q.swap[0] || q.swap[1])return "options";
    for(const auto &c:q.colors)if(c.type || c.second)return "a colour conversion";
    if(j.output.fill && (q.red|q.green|q.blue))return "a colour that is not black";
    /* GRAS_A2D_DEST_TL/BR are 14 bits per coordinate; never narrow an unchecked coordinate. */
    const uint32_t sizes[]={q.width,q.height,q.targetWidth,q.targetHeight};
    for(uint32_t v:sizes)if(!v || v>16384)return "a surface's size";
    for(uint64_t v:q.from)if(v>uint64_t(16384)<<16)return "the source's rectangle";
    for(uint32_t v:q.to)if(v>16384)return "the destination's rectangle";
    r.width=q.width;r.height=q.height;r.targetWidth=q.targetWidth;r.targetHeight=q.targetHeight;
    const auto pixel=[](uint64_t v) {return int((v+32768)>>16);};          /* the engine takes whole ones */
    const int left=pixel(q.from[0]),top=pixel(q.from[1]);
    r.source={left,top,pixel(q.from[0]+q.from[2])-left,pixel(q.from[1]+q.from[3])-top};
    r.destination={int(q.to[0]),int(q.to[1]),int(q.to[2]),int(q.to[3])};
    if(!(q.from[0]|q.from[1]|q.from[2]|q.from[3]))r.source={0,0,int(r.width),int(r.height)};
    if(!(q.to[0]|q.to[1]|q.to[2]|q.to[3]))r.destination={0,0,int(r.targetWidth),int(r.targetHeight)};
    if(!j.output.fill && !r.source.in(r.width,r.height))return "the source's rectangle";
    return r.destination.in(r.targetWidth,r.targetHeight)?nullptr:"the destination's rectangle";
}

/* The surfaces were looked up, a write-only request has no source. */
inline const char *mirrorFormats(MirrorJob &j)
{
    const MirrorSurface &from=j.from,&to=j.to;
    GpuScale &r=j.r;
    const bool extended=to.format==0x77333072;                             /* 'w30r' */
    if(!to.fits(r.targetWidth,r.targetHeight))return "the destination's memory";
    j.output.pixels=to.pixels;
    /* GopCompose.h: black and white of 'w30r' are 384 and 894 of 1023. */
    j.output.black=extended?0x3602:0;
    if(to.pixels.flagsBytes)j.output.format=A8XX_FMT6_10_10_10_2_UNORM_DEST|A8XX_A2D_BUFFER_UBWC;
    else if(to.format==0x42475241)j.output.format=A8XX_FMT6_8_8_8_8_UNORM|A8XX_A2D_BUFFER_BGRA;
    else if(to.format==0x6c313072 || extended)j.output.format=A8XX_FMT6_10_10_10_2_UNORM_DEST|A8XX_A2D_BUFFER_BGRA;
    else if(to.format==0x52476841)j.output.format=A8XX_FMT6_16_16_16_16_FLOAT;
    else return "the destination's format";
    if(j.output.fill)return nullptr;
    if(!from.fits(r.width,r.height) || from.object==to.object || from.memory==to.memory)return "the source's memory";
    r.format=from.format;r.pixels=from.pixels;
    if(!adreno830ScaleSource(r))return "the source's format";
    /* The engine scales the codes and does not move them to another range. */
    return (from.format==0x77333072)==extended?nullptr:"the two formats' ranges";
}

/* Whoever asks for the destination from now on gets the picture. useSurface consumes the lookup reference even on failure (GpuResidency.cpp). */
inline IOReturn mirrorSend(Adreno830Scaler &scaler,GpuDevice &device,MirrorJob &j)
{
    GpuConnection *const connection=scaler.connection();
    const auto import=[&](MirrorSurface &s,GpuBoCreated &bo) {
        OSObject *object=s.object;s.object=nullptr;
        return device.useSurface(connection,object,s.memory,s.offset,s.bytes,&bo);
    };
    GpuBoCreated source{},target{};
    IOReturn status=j.output.fill?kIOReturnSuccess:import(j.from,source);
    if(!status)status=import(j.to,target);
    if(!status)status=scaler.submit(j.r,source,target,&j.output,&j.job);
    if(target.handle)device.closeHandle(connection,target.handle);
    if(source.handle)device.closeHandle(connection,source.handle);
    return status;
}

/* The rest of an accepted request. The events' next values are due whatever became of the picture: others wait for them. */
template<class Wait,class Send,class Finish,class Signal> IOReturn mirrorRun(MirrorJob &j,Wait wait,Send send,Finish finish,Signal signal)
{
    if(!j.sent) {
        for(int i=0;i<2;++i)if(j.events[i])wait(j.events[i],j.q.events[i].wait);
        send(j);
    }
    const IOReturn status=j.status?j.status:finish(j.job);
    for(int i=0;i<2;++i)if(j.events[i])signal(j.events[i],j.q.events[i].signal);
    return status;
}

inline void mirrorDone(MirrorJob *j)
{
    OSObject *const held[]={j->from.object,j->to.object,j->events[0],j->events[1]};
    for(OSObject *o:held)if(o)o->release();
    delete j;
}
