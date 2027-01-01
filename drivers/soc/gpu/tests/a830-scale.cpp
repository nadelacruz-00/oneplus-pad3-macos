/* SPDX-License-Identifier: MIT */
/* The external display's frames drawn at the size of its mode (Adreno830Scale.h): what the 2D engine is told, behind whose jobs it runs, how
 * a job that goes wrong ends, and what stays wired. */
#include "GpuRig.h"
#include "Adreno830Mirror.h"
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

/* WindowServer's requests (26C91): every copy has option bits 12, 13 and 53, the border of a picture of another shape 13, 49 and 53. */
constexpr uint64_t bits(auto... at) {return ((UINT64_C(1)<<at)|...);}
constexpr uint64_t Copy=bits(12,13,53),Fill=bits(13,49,53);

static MirrorJob mirrorJob(uint64_t options=Copy)
{
    unsigned char raw[0x1b0]={};
    auto put=[&](unsigned at,auto value) {std::memcpy(raw+at,&value,sizeof value);};
    put(0,1);put(4,2);put(8,13ull);put(16,17ull);put(24,19ull);put(32,options);
    put(0x28,4ull<<16);put(0x38,600ull<<16);put(0x40,360ull<<16);put(0x48,640);put(0x4c,360);
    put(0x60,12);put(0x64,8);put(0x68,280);put(0x6c,160);put(0x70,320);put(0x74,180);
    if(options&MirrorWriteOnly)put(0xcc,uint16_t(0xff));
    MirrorJob j{};
    std::memcpy(&j.q,raw,sizeof raw);
    return j;
}

static void mirrorRequests()
{
    for(const uint64_t options:{Copy,Copy|bits(8),Copy|bits(52),Copy|bits(7),Fill,Fill|bits(52)}) {
        MirrorJob j=mirrorJob(options);
        CHECK(!mirrorGeometry(j) && j.output.fill==!!(options&MirrorWriteOnly) && j.output.nearest==!!(options&MirrorNearest));
        CHECK(j.r.source.x==4 && !j.r.source.y && j.r.source.w==600 && j.r.source.h==360);
        CHECK(j.r.destination.x==12 && j.r.destination.y==8 && j.r.destination.w==280 && j.r.destination.h==160);
    }
    /* A rotation, a custom filter, a rectangle of zeros, a colour conversion and the scaler's other work. */
    for(const unsigned bit:{0,6,28,30,36,40,54}) {MirrorJob j=mirrorJob(Copy|bits(bit));CHECK(mirrorGeometry(j));}
    const auto refused=[](auto change,uint64_t options=Copy) {MirrorJob j=mirrorJob(options);change(j.q);CHECK(mirrorGeometry(j));};
    refused([](MirrorRequest &q) {q.swap[1]=1;});
    for(int i=0;i<4;++i) {
        refused([i](MirrorRequest &q) {q.colors[i].type=1;});
        refused([i](MirrorRequest &q) {q.colors[i].second=1;});
    }
    refused([](MirrorRequest &q) {q.green=1;},Fill);
    refused([](MirrorRequest &q) {q.from[0]=41<<16;});
    refused([](MirrorRequest &q) {q.from[3]=UINT64_MAX;});
    refused([](MirrorRequest &q) {q.to[0]=41;},Fill);
    refused([](MirrorRequest &q) {q.targetWidth=0;});
    refused([](MirrorRequest &q) {q.height=16385;});
    {
        MirrorJob j=mirrorJob();   /* no rectangles: all of both */
        for(auto &v:j.q.from)v=0;
        for(auto &v:j.q.to)v=0;
        CHECK(!mirrorGeometry(j) && j.r.source.w==640 && j.r.source.h==360 && j.r.destination.w==320 && j.r.destination.h==180);
    }
    {
        MirrorJob j=mirrorJob();   /* from half a pixel on to the last one: whole pixels, none past the end */
        j.q.from[0]=0x8000;j.q.from[2]=(640ull<<16)-0x8000;
        CHECK(!mirrorGeometry(j) && j.r.source.x==1 && j.r.source.w==639);
    }
}

static void mirrorWords()
{
    Scale s;
    const SurfacePixels compressed=gpuScalePixels(640,360),plain{64,2560,4,0,0};
    constexpr uint32_t Bgra=0x42475241,L10r=0x6c313072,W30r=0x77333072,Half=0x52476841;
    /* The destination's word, the engine's control and output words, and black: eight bits a colour as such, the others through half floats. */
    const struct {uint32_t from;bool packed;uint32_t to;bool flags;uint32_t format,control,made,black,opaque;} kinds[]={
        {Bgra,true,Bgra,false,0x430,0x0f03000,0xf180,0,0xff},{Bgra,false,Bgra,true,0x1337,0x3f03700,0xf310,0,0x3c00},
        {L10r,true,L10r,false,0x437,0x3f03700,0xf310,0,0x3c00},{W30r,true,W30r,false,0x437,0x3f03700,0xf310,0x3602,0x3c00},
        {Bgra,true,Half,false,0x62,0x3f06200,0xf310,0,0x3c00}};
    const auto surface=[&](MirrorSurface &m,uint32_t format,const SurfacePixels &p) {
        m={static_cast<OSObject *>(s.frame),s.frame->memory,0,s.frame->bytes,p,format};
    };
    for(const auto &kind:kinds)for(const uint64_t options:{Copy,Copy|bits(7),Fill}) {
        MirrorJob j=mirrorJob(options);
        const bool fill=options==Fill;
        const SurfacePixels out=kind.flags?gpuScalePixels(320,180):SurfacePixels{64,kind.to==Half?2560u:1344u,kind.to==Half?8u:4u,0,0};
        CHECK(!mirrorGeometry(j));
        IOSurface *target=Rig::surface(2,1<<20,{&s.app.task});
        if(!fill)surface(j.from,kind.from,kind.packed?compressed:plain);
        j.to={static_cast<OSObject *>(target),target->memory,0,target->bytes,out,kind.to};
        j.from.bytes=j.from.bytes?gpuScaleBytes(j.from.pixels,360):0;
        CHECK(j.from.bytes<=s.frame->bytes);
        const char *why=mirrorFormats(j);
        CHECK(!why);
        uint32_t words[Adreno830ScaleWords];
        const auto blits=decode(words,adreno830ScaleWords(j.r,0x10000,0x20000,words,&j.output));
        CHECK(blits.size()==1);
        const auto &r=blits[0].regs;
        CHECK(r.at(0x8c17)==kind.format && r.at(0x8c00)==(kind.control|(fill?0x80:0)) && r.at(0xa9bf)==kind.made);
        CHECK(pair(blits[0],0x8c18)==0x20000+out.offset && r.at(0x8c1a)==out.bytesPerRow/64 && !!pair(blits[0],0x8c20)==kind.flags);
        CHECK(r.at(0x8505)==A8XX_REG_XY(12,8) && r.at(0x8506)==A8XX_REG_XY(291,167));
        if(fill) {
            for(int i=0;i<3;++i)CHECK(r.at(0x8c2c+i)==kind.black);
            CHECK(r.at(0x8c2f)==kind.opaque && !r.count(0xb2c0));
        }else {
            CHECK(r.at(0x8501)==4<<8 && r.at(0x8502)==603<<8 && !r.count(0x8c2c));
            CHECK((r.at(0xb2c0)>>16&3)==(options&MirrorNearest?0:1));
        }
    }
    const auto refused=[&](auto change) {
        MirrorJob j=mirrorJob();
        CHECK(!mirrorGeometry(j));
        IOSurface *target=Rig::surface(2,1344*180+64,{&s.app.task});
        surface(j.from,Bgra,compressed);
        j.to={static_cast<OSObject *>(target),target->memory,0,target->bytes,{64,1344,4,0,0},Bgra};
        CHECK(!mirrorFormats(j));
        change(j);
        CHECK(mirrorFormats(j));
    };
    refused([&](MirrorJob &j) {j.from.format=W30r;});
    refused([&](MirrorJob &j) {j.to.format=W30r;});
    refused([&](MirrorJob &j) {j.to.format=0;});
    refused([&](MirrorJob &j) {j.to.object=j.from.object;});
    refused([&](MirrorJob &j) {--j.to.bytes;});
    refused([&](MirrorJob &j) {j.to.pixels.offset=UINT64_MAX;});
    refused([&](MirrorJob &j) {++j.to.pixels.bytesPerRow;});
    refused([&](MirrorJob &j) {++j.to.offset;});
    refused([&](MirrorJob &j) {j.from.bytes=4096;});
}

/* A request of Scale's frame and a target of 320 x 180, looked up as the service does. */
static MirrorJob mirrorLooked(Scale &s,IOSurface *target,uint64_t options)
{
    MirrorJob j=mirrorJob(options);
    CHECK(!mirrorGeometry(j));
    if(!j.output.fill) {s.frame->retain();j.from={static_cast<OSObject *>(s.frame),s.frame->memory,0,s.frame->bytes,s.request.pixels,0x42475241};}
    target->retain();
    j.to={static_cast<OSObject *>(target),target->memory,0,target->bytes,{0,1344,4,0,0},0x42475241};
    CHECK(!mirrorFormats(j));
    return j;
}

/* Sent, it is behind the job that draws the source and before one that reads the destination, both on other rings. */
static void mirrorOrder()
{
    for(const uint64_t options:{Copy,Fill}) {
        Scale s;
        IOSurface *target=Rig::surface(2,1344*180,{&s.app.task});
        MirrorJob j=mirrorLooked(s,target,options);
        const auto w=s.app.queue(),reader=s.app.queue();
        s.app.submit(w.handle,{{s.app.ib(7)},{{s.app.import(j.output.fill?2:1).handle,GpuSurfaceWrite,0}}});
        CHECK(!mirrorSend(s.scaler,s.rig.device,j) && !j.from.object && !j.to.object && target->current);
        s.app.submit(reader.handle,{{s.app.ib(9)},{{s.app.import(2).handle,GpuSurfaceRead,0}}});
        s.rig.run();
        CHECK(!s.scaler.finish(j.job));
        CHECK((s.rig.ran==std::vector<uint32_t>{7,s.begins,9}) && s.rig.faults.empty());
    }
}

/* Each job in line keeps its words until the GPU is done with it, and one the GPU hung in takes those behind it along. */
static void mirrorLine()
{
    Scale s;
    IOSurface *target=Rig::surface(2,1344*180,{&s.app.task});
    std::vector<uint64_t> jobs;
    const auto send=[&] {
        MirrorJob j=mirrorLooked(s,target,Fill);
        CHECK(!mirrorSend(s.scaler,s.rig.device,j));
        jobs.push_back(j.job);
    };
    while(s.scaler.room() && jobs.size()<100)send();
    CHECK(jobs.size()==32);
    s.rig.run();
    for(const uint64_t job:jobs)CHECK(!s.scaler.finish(job));
    CHECK(s.scaler.room() && s.rig.ran.size()==32);

    jobs.clear();
    send();send();
    s.rig.hang_at=s.begins;
    s.rig.run();
    s.rig.hang_at=0;
    s.rig.recover(true);
    s.rig.run();
    for(const uint64_t job:jobs)CHECK(s.scaler.finish(job)==kIOReturnIOError);
    jobs.clear();
    send();
    s.rig.run();
    CHECK(!s.scaler.finish(jobs[0]));
}

/* What was not sent with the request is once its events came. Whoever waits for the two surfaces goes on, also after a picture that failed. */
static void mirrorEvents()
{
    for(const IOReturn result:{kIOReturnSuccess,kIOReturnIOError})for(const bool sent:{false,true})for(const int has:{0,1,2,3}) {
        if(sent && has)continue;
        IOSurface *const event[2]={Rig::surface(1,4096,{}),Rig::surface(2,4096,{})};
        MirrorJob j=mirrorJob();
        j.sent=sent;j.job=5;
        std::vector<uint64_t> seen,due;
        for(int i=0;i<2;++i)if(has>>i&1) {
            j.events[i]=static_cast<OSObject *>(event[i]);
            j.q.events[i]={1,0,10u+i,20u+i};
            due.push_back(10+i);
        }
        if(!sent)due.push_back(1);
        due.push_back(5);
        for(int i=0;i<2;++i)if(has>>i&1)due.push_back(20+i);
        const auto note=[&](OSObject *,uint64_t value) {seen.push_back(value);};
        CHECK(mirrorRun(j,note,[&](MirrorJob &) {seen.push_back(1);},[&](uint64_t job) {seen.push_back(job);return result;},note)==result && seen==due);
        j.sent=true;j.status=kIOReturnNoMemory;seen.clear();
        CHECK(mirrorRun(j,note,[&](MirrorJob &) {seen.push_back(1);},[&](uint64_t job) {seen.push_back(job);return result;},note)==kIOReturnNoMemory);
        CHECK(seen.size()==size_t(has&1)+(has>>1));
    }
}

int main()
{
    std::setvbuf(stdout,nullptr,_IONBF,0);
    instructions();mirrorRequests();mirrorWords();mirrorOrder();mirrorLine();mirrorEvents();order();targets();endings();
    HostShutdown();
    if(!failures)std::puts("a830 scale: ok");
    return failures!=0;
}
