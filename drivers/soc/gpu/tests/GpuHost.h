/* SPDX-License-Identifier: MIT */
/* Doubles for the tests of Sm8750Gpu/core: the IOKit memory the core uses, and the machine below it (RAM, the SMMU's walk and TLB, a CP
 * that runs the ring). Authored, not XNU headers. */
#ifndef GPU_HOST_H
#define GPU_HOST_H
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <utility>
#include <vector>

using IOReturn=int;
using IOOptionBits=unsigned;
using IOByteCount=size_t;
using addr64_t=uint64_t;
using IODirection=unsigned;
using task_t=void *;
constexpr IOReturn ioReturn(unsigned code) {return IOReturn(0xe0000000u|code);}
constexpr IOReturn kIOReturnSuccess=0,kIOReturnNoMemory=ioReturn(0x2bd),kIOReturnNoResources=ioReturn(0x2be),kIOReturnNotPrivileged=ioReturn(0x2c1),
    kIOReturnBadArgument=ioReturn(0x2c2),kIOReturnUnsupported=ioReturn(0x2c7),kIOReturnIOError=ioReturn(0x2ca),kIOReturnBusy=ioReturn(0x2d5),
    kIOReturnTimeout=ioReturn(0x2d6),kIOReturnNotReady=ioReturn(0x2d8),kIOReturnNotWritable=ioReturn(0x2de),
    kIOReturnNotPermitted=ioReturn(0x2e2),kIOReturnAborted=ioReturn(0x2eb),kIOReturnNotResponding=ioReturn(0x2ed),kIOReturnNotFound=ioReturn(0x2f0);
constexpr unsigned kIODirectionNone=0,kIODirectionOut=2,kIODirectionInOut=3,kIOMemoryMapperNone=0x800,kIOMemoryPhysicallyContiguous=0x10,
    kIOMemoryPersistent=0x10000,kIOMemoryPageable=0x400,kIOMemoryPurgeable=0x20000,kIOMapWriteCombineCache=0x400000;
constexpr IOOptionBits kIOMemoryPurgeableKeepCurrent=1,kIOMemoryPurgeableNonVolatile=2,kIOMemoryPurgeableVolatile=3,kIOMemoryPurgeableEmpty=4;
inline task_t kernel_task=reinterpret_cast<task_t>(1);
inline void *IOMallocZero(size_t bytes) {return std::calloc(1,bytes);}
inline void IOFree(void *p,size_t) {std::free(p);}
#define IONew(type,count) static_cast<type *>(std::malloc(sizeof(type)*(count)))
#define IODelete(p,type,count) std::free(p)
#define IONewData(type,count) static_cast<type *>(std::malloc(sizeof(type)*(count)))
#define IODeleteData(p,type,count) std::free(p)

enum : size_t {Page=4096};

class OSObject {
public:
    virtual void release()=0;
protected:
    ~OSObject()=default;
};

/* Physical memory: no two pages handed out are neighbours, unless asked for. */
class Ram {
    std::map<uint64_t,uint8_t *> pages_;
    uint64_t next_=UINT64_C(0x980000000);
public:
    uint64_t take(uint8_t *host,bool neighbour)
    {
        next_+=neighbour?Page:2*Page;
        pages_[next_]=host;
        return next_;
    }
    void give(uint64_t physical) {pages_.erase(physical);}
    uint8_t *at(uint64_t physical) const
    {
        const auto page=pages_.find(physical&~uint64_t(Page-1));
        return page==pages_.end()?nullptr:page->second+physical%Page;
    }
    size_t resident() const {return pages_.size();}
};
inline Ram ram;

/* A VM object. */
struct Pages {
    static inline Pages *newest;                       /* the last one made */
    uint8_t *bytes;
    std::vector<uint64_t> physical;
    unsigned wired=0;
    bool read_only=false,contiguous=false,refused=false;   /* refused: nobody can wire them */
    std::function<void()> unwired;                     /* once, right after the last holder let go */
    IOOptionBits purge=kIOMemoryPurgeableNonVolatile;
    explicit Pages(size_t size):bytes(static_cast<uint8_t *>(std::aligned_alloc(Page,size))),physical(size/Page)
    {
        std::memset(bytes,0,size);
        newest=this;
    }
    ~Pages() {evict();std::free(bytes);}
    Pages(const Pages &)=delete;
    Pages &operator=(const Pages &)=delete;
    void populate()
    {
        for(size_t i=0;i<physical.size();++i)if(!physical[i])physical[i]=ram.take(bytes+i*Page,contiguous && i);
    }
    void evict()
    {
        for(uint64_t &p:physical)if(p) {ram.give(p);p=0;}
    }
};
using PagesRef=std::shared_ptr<Pages>;

/* An address space: what is at an address now. */
struct Task {
    std::map<uint64_t,PagesRef> at;
    uint8_t *place(uint64_t address,size_t bytes) {return (at[address]=std::make_shared<Pages>(bytes))->bytes;}
};

inline int descriptors_alive;
class IOMemoryDescriptor {
    int references_=1;
protected:
    IODirection direction_;
public:
    PagesRef pages;
    IOMemoryDescriptor(PagesRef p,IODirection d):direction_(d),pages(std::move(p)) {++descriptors_alive;}
    virtual ~IOMemoryDescriptor() {--descriptors_alive;}
    void retain() {++references_;}
    void release() {if(!--references_)delete this;}
    size_t getLength() const {return pages->physical.size()*Page;}
    static IOMemoryDescriptor *withAddressRange(uint64_t address,uint64_t bytes,IOOptionBits options,task_t task)
    {
        const auto &at=static_cast<Task *>(task)->at;
        const auto found=at.find(address);
        if(found==at.end() || found->second->physical.size()*Page<bytes || !(options&kIOMemoryPersistent))return nullptr;
        return new IOMemoryDescriptor(found->second,options&3);
    }
    IOReturn prepare(IODirection d=kIODirectionNone)
    {
        if(pages->refused)return kIOReturnNoMemory;
        if(pages->read_only && (d?d:direction_)!=kIODirectionOut)return kIOReturnNotWritable;
        ++pages->wired;
        pages->populate();
        return kIOReturnSuccess;
    }
    IOReturn complete(IODirection=kIODirectionNone)
    {
        if(!--pages->wired && pages->unwired)std::exchange(pages->unwired,nullptr)();
        return kIOReturnSuccess;
    }
    addr64_t getPhysicalSegment(IOByteCount offset,IOByteCount *length,IOOptionBits) const
    {
        if(!pages->wired)return 0;
        size_t next=offset/Page+1;                     /* as far as the pages adjoin */
        while(next<pages->physical.size() && pages->physical[next]==pages->physical[next-1]+Page)++next;
        *length=next*Page-offset;
        return pages->physical[offset/Page]+offset%Page;
    }
    IOReturn setPurgeable(IOOptionBits state,IOOptionBits *before)
    {
        *before=pages->purge;
        if(state==kIOMemoryPurgeableKeepCurrent)return kIOReturnSuccess;
        pages->purge=state;
        if(state==kIOMemoryPurgeableEmpty && !pages->wired) {pages->evict();std::memset(pages->bytes,0,getLength());}
        return kIOReturnSuccess;
    }
};
class IOBufferMemoryDescriptor final:public IOMemoryDescriptor {
    using IOMemoryDescriptor::IOMemoryDescriptor;
    static IOBufferMemoryDescriptor *make(IOOptionBits options,size_t bytes)
    {
        auto pages=std::make_shared<Pages>(bytes);
        pages->contiguous=options&kIOMemoryPhysicallyContiguous;
        return new IOBufferMemoryDescriptor(std::move(pages),options&3);
    }
public:
    static IOBufferMemoryDescriptor *inTaskWithOptions(task_t,IOOptionBits options,size_t bytes,size_t) {return make(options,bytes);}
    static IOBufferMemoryDescriptor *inTaskWithPhysicalMask(task_t,IOOptionBits options,size_t bytes,uint64_t) {return make(options,bytes);}
    void *getBytesNoCopy() {return pages->bytes;}
};
class IOMemoryMap {
    IOMemoryDescriptor *memory_;
public:
    explicit IOMemoryMap(IOMemoryDescriptor *memory):memory_(memory) {memory->retain();}
    ~IOMemoryMap() {memory_->release();}
};
#endif
