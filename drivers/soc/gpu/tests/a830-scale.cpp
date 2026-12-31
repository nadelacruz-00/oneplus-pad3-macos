/* SPDX-License-Identifier: MIT */
/* The external display's frames drawn at the size of its mode (Adreno830Scale.h): what the 2D engine is told, behind whose jobs it runs, how
 * a job that goes wrong ends, and what stays wired. */
#include "GpuRig.h"
#include "Adreno830Scale.h"
#include <thread>

struct Blit {std::map<uint32_t,uint32_t> regs;};
/* The registers as they are at each CP_BLIT. */
static std::vector<Blit> decode(const uint32_t *words,size_t count)
{
    std::vector<Blit> blits;
    Blit now;
    size_t at=0;
    while(at<count) {
        const uint32_t header=words[at],type=header>>28,n=type==4?header&0x7f:header&0x3fff;
        const uint32_t what=type==4?header>>8&0x3ffff:header>>16&0x7f;
        uint32_t again=0;
        CHECK((type==4?AdrenoPM4Type4:AdrenoPM4Type7)(what,n,&again)==AdrenoPM4Success && again==header);
        if(type==4)for(uint32_t i=0;i<n;++i)now.regs[what+i]=words[at+1+i];
        if(type==7 && what==A8XX_PM4_CP_BLIT) {CHECK(n==1 && words[at+1]==A8XX_CP_BLIT_OP_SCALE);blits.push_back(now);}
        at+=1+n;
    }
    CHECK(at==count);
    return blits;
}
static uint64_t pair(const Blit &b,uint32_t reg) {return b.regs.at(reg)|uint64_t(b.regs.at(reg+1))<<32;}

static void instructions()
{
    constexpr uint64_t from=UINT64_C(0x123450000),to=UINT64_C(0x298760000);
    constexpr struct {uint32_t w,h,tw,th;} sizes[]={{4800,2700,3840,2160},{5120,2880,2560,1440},{6400,3600,3840,2160},{1920,1080,2560,1440}};
    /* The source's texture word, with Mesa's a6xx_format in the low byte and bit 10 where blue comes first: '&BGA', compressed, has ten bits a
     * colour (0x36, as a destination 0x37 through half floats), then come the formats WindowServer hands on: 'BGRA', 'l10r', 'w30r', 'w40a',
     * 'L565' and 'RGhA'. */
    constexpr struct {uint32_t format,bytes,info;} kinds[]={{0x26424741,0,0x511336},{0x42475241,4,0x510430},{0x6c313072,4,0x510436},
        {0x77333072,4,0x510436},{0x77343061,8,0x510460},{0x4c353635,2,0x51040e},{0x52476841,8,0x510062}};
    for(const auto &s:sizes)for(const auto &kind:kinds) {
        const bool compressed=!kind.bytes;
        const SurfacePixels in=compressed?gpuScalePixels(s.w,s.h):SurfacePixels{128,s.w*kind.bytes+64,kind.bytes,0,0},made=gpuScalePixels(s.tw,s.th);
        GpuScale r{nullptr,in,s.w,s.h,{0,0,int(s.w),int(s.h)},nullptr,s.tw,s.th,{0,0,int(s.tw),int(s.th)},0,0,kind.format};
        uint32_t words[Adreno830ScaleWords];
        size_t count=adreno830ScaleWords(r,from,to,words);
        CHECK(count<=Adreno830ScaleWords);
        const auto whole=decode(words,count);
        CHECK(whole.size()==1);
        const Blit &b=whole[0];
        CHECK(b.regs.at(0xb2c0)==kind.info && b.regs.at(0xb2c1)==(s.w|s.h<<15));
        CHECK(pair(b,0xb2c2)==from+in.offset && b.regs.at(0xb2c4)==in.bytesPerRow*8);
        CHECK(pair(b,0xb2ca)==(compressed?from+in.offset-in.flagsBytes:0));
        CHECK(b.regs.at(0xb2cc)==(compressed?in.flagsBytesPerRow/64|uint32_t(in.flagsBytes/512)<<11:0));
        CHECK(b.regs.at(0x8c17)==0x1337 && pair(b,0x8c18)==to+made.offset && b.regs.at(0x8c1a)==made.bytesPerRow/64);
        CHECK(pair(b,0x8c20)==to && b.regs.at(0x8c22)==(made.flagsBytesPerRow/64|uint32_t(made.flagsBytes/512)<<11));
        CHECK(b.regs.at(0x8c00)==0x3f03700 && b.regs.at(0x8500)==0x3f03700 && b.regs.at(0xa9bf)==0xf310);
        /* All of it, from the first pixel to the last. */
        CHECK(!b.regs.at(0x8501) && b.regs.at(0x8502)==(s.w-1)<<8 && !b.regs.at(0x8503) && b.regs.at(0x8504)==(s.h-1)<<8);
        CHECK(!b.regs.at(0x8505) && b.regs.at(0x8506)==A8XX_REG_XY(s.tw-1,s.th-1));

        r.source={16,8,int(s.w)-32,int(s.h)-16};
        r.destination={0,90,int(s.tw),int(s.th)-180};
        count=adreno830ScaleWords(r,from,to,words);
        CHECK(count<=Adreno830ScaleWords);
        const auto boxed=decode(words,count);
        CHECK(boxed.size()==2);
        CHECK(boxed[0].regs.at(0x8c00)==0x3f03780 && !boxed[0].regs.at(0x8505) && boxed[0].regs.at(0x8506)==A8XX_REG_XY(s.tw-1,s.th-1));
        for(uint32_t i=0;i<4;++i)CHECK(!boxed[0].regs.at(0x8c2c+i));
        CHECK(boxed[1].regs.at(0x8c00)==0x3f03700 && boxed[1].regs.at(0x8505)==90u<<16 && boxed[1].regs.at(0x8506)==A8XX_REG_XY(s.tw-1,s.th-91));
        CHECK(boxed[1].regs.at(0x8501)==16<<8 && boxed[1].regs.at(0x8502)==(s.w-17)<<8 && boxed[1].regs.at(0x8503)==8<<8 &&
            boxed[1].regs.at(0x8504)==(s.h-9)<<8);
    }
    /* A column past an odd width: the filter's coordinates reach it, the texture ends before it. */
    {
        const SurfacePixels in=gpuScalePixels(5119,2880);
        const GpuScale r{nullptr,in,5119,2880,{0,0,5120,2880},nullptr,2560,1440,{0,0,2560,1440},0,0,0};
        uint32_t words[Adreno830ScaleWords];
        const auto blits=decode(words,adreno830ScaleWords(r,from,to,words));
        CHECK(blits.size()==1 && blits[0].regs.at(0xb2c1)==(5119|2880<<15) && blits[0].regs.at(0x8502)==5119<<8);
        CHECK(in.bytesPerRow>=5120*4);   /* and what lies there is the surface's */
    }
    /* The display's window for a picture is 64 MiB (DpuSmmu.h, kExternalSurfaces). */
    CHECK(gpuScaleBytes(gpuScalePixels(5120,2880),2880)==233472+58982400);
}

/* A frame of 640 x 360, a target of 320 x 180, and the kernel's memory. */
struct Scale {
    Rig rig;
    Task kernel;
    Client compositor{rig,"compositor",true},app{rig,"app"};
    Client opener{rig,"external display",true};
    GpuConnection *const connection=opener.c;
    Adreno830Scaler scaler;
    IOSurface *frame;
    uint32_t begins=0;
    GpuScale request{};
    std::vector<IOBufferMemoryDescriptor *> targets;
    Scale()
    {
        kernel_task=&kernel;
        const SurfacePixels p=gpuScalePixels(640,360);
        frame=Rig::surface(1,gpuScaleBytes(p,360),{&compositor.task,&app.task});
        CHECK(!scaler.start(&rig.device,std::exchange(opener.c,nullptr)) && scaler.ready());
        request={static_cast<OSObject *>(frame),p,640,360,{0,0,640,360},target(),320,180,{0,0,320,180},0,0,0};
        AdrenoPM4Type7(A8XX_PM4_CP_THREAD_CONTROL,1,&begins);
    }
    ~Scale()
    {
        scaler.stop();
        rig.settle();
        for(auto *t:targets) {CHECK(rig.device.lost() || !t->pages->wired);t->release();}
    }
    IOBufferMemoryDescriptor *target()
    {
        auto *t=IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task,kIODirectionInOut,gpuScaleBytes(gpuScalePixels(320,180),180),Page);
        kernel.at[reinterpret_cast<uint64_t>(t->getBytesNoCopy())]=t->pages;
        targets.push_back(t);
        return t;
    }
    IOReturn draw()
    {
        frame->retain();
        return scaler.draw(request,static_cast<OSObject *>(frame),frame->memory,frame->offset,frame->bytes);
    }
    /* meanwhile: once it waits for the GPU. */
    template<class Meanwhile> IOReturn draw(Meanwhile meanwhile)
    {
        IOReturn status=kIOReturnBusy;
        std::thread waits([&] {status=draw();});
        while(!__atomic_load_n(&connection->slots.waiting,__ATOMIC_ACQUIRE))std::this_thread::yield();
        meanwhile();
        waits.join();
        return status;
    }
    IOReturn drawn() {return draw([&] {rig.run();});}
};

/* Behind the job that draws the frame, be it on the same ring or, a program's, on another one, and handed over before that one ran. */
static void order()
{
    for(const bool same:{true,false}) {
        Scale s;
        Client &writer=same?s.compositor:s.app;
        const auto q=writer.queue();
        writer.submit(q.handle,{{writer.ib(7)},{{writer.import(1).handle,GpuSurfaceWrite,0}}});
        CHECK(!s.draw([&] {
            s.rig.settle();
            CHECK(s.rig.ran.empty() && s.rig.onRing(A830Rings::Desktop)==(same?2:0) && s.rig.onRing()==(same?2:1));
            s.rig.run();
        }));
        CHECK((s.rig.ran==std::vector<uint32_t>{7,s.begins}) && s.rig.faults.empty());
    }
}

/* Two targets in turn are brought to the GPU once. A third takes the place of the first, and stop() lets go of all. */
static void targets()
{
    Scale s;
    IOBufferMemoryDescriptor *const one=s.request.target,*const two=s.target(),*const three=s.target();
    CHECK(!s.drawn());
    s.request.target=two;
    CHECK(!s.drawn());
    const unsigned wired=one->pages->wired;
    CHECK(wired && two->pages->wired==wired);
    s.request.target=one;
    CHECK(!s.drawn() && one->pages->wired==wired && two->pages->wired==wired);
    s.request.target=three;
    CHECK(!s.drawn());
    s.rig.settle();
    CHECK(!one->pages->wired && two->pages->wired==wired && three->pages->wired==wired);
    const int pages=s.rig.pages_done;
    s.scaler.stop();
    s.rig.settle();
    CHECK(!s.scaler.ready() && !two->pages->wired && !three->pages->wired && s.rig.pages_done==pages+1);
}

/* No picture, and the next one is drawn as if nothing had been: what names pixels outside the surface or the target, and a job the GPU hung in.
 * Once the GPU is gone nobody waits for it. */
static void endings()
{
    Scale s;
    GpuScale good=s.request;
    --s.request.pixels.bytesPerRow;s.request.pixels.offset=s.frame->bytes;
    CHECK(s.draw()==kIOReturnBadArgument);
    s.request=good;s.request.source.x=1;
    CHECK(s.draw()==kIOReturnBadArgument);
    s.request.width=639;s.request.source={0,0,640,360};   /* one column more than an odd width is not outside, two are */
    CHECK(!s.drawn());
    s.request.width=638;
    CHECK(s.draw()==kIOReturnBadArgument);
    s.request=good;s.request.destination.y=-1;
    CHECK(s.draw()==kIOReturnBadArgument);
    s.request=good;
    CHECK(!s.rig.onRing() && !s.drawn());

    s.rig.hang_at=s.begins;
    CHECK(s.draw([&] {s.rig.run();s.rig.hang_at=0;s.rig.recover(true);s.rig.run();})==kIOReturnIOError);
    CHECK(!s.drawn());

    CHECK(s.draw([&] {s.rig.device.halt(true);s.rig.device.lose();})==kIOReturnAborted);
    CHECK(s.draw()!=kIOReturnSuccess);
}

int main()
{
    std::setvbuf(stdout,nullptr,_IONBF,0);
    instructions();order();targets();endings();
    HostShutdown();
    if(!failures)std::puts("a830 scale: ok");
    return failures!=0;
}
