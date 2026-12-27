/* SPDX-License-Identifier: MIT */
#ifndef GPU_PLATFORM_H
#define GPU_PLATFORM_H
#include "A830Sched.h"
#include <stdint.h>

/* The two locks of the core. GpuMutex may be held across a sleep; GpuSpin is what the fence interrupt takes. init() allocates them:
 * the driver's objects are static and the kernel has no allocator when their constructors run. */
#ifdef ADRENO830_HOST_TEST
#include <mutex>
#include <stdio.h>
class GpuMutex {
    std::mutex m_;
public:
    bool init() {return true;}
    void lock() {m_.lock();}
    void unlock() {m_.unlock();}
};
using GpuSpin=GpuMutex;
#else
#include <IOKit/IOLocks.h>
#include <libkern/libkern.h>
#include <machine/machine_routines.h>
class GpuMutex {
    IOLock *lock_=nullptr;
public:
    bool init() {return lock_ || (lock_=IOLockAlloc());}
    void lock() {IOLockLock(lock_);}
    void unlock() {IOLockUnlock(lock_);}
};
class GpuSpin {
    IOSimpleLock *lock_=nullptr;
    IOInterruptState interrupts_=0;                    /* the holder's */
public:
    bool init() {return lock_ || (lock_=IOSimpleLockAlloc());}
    void lock() {const IOInterruptState before=IOSimpleLockLockDisableInterrupt(lock_);interrupts_=before;}
    void unlock() {IOSimpleLockUnlockEnableInterrupt(lock_,interrupts_);}
};
#endif

template<class Lock> class GpuHeld {
    Lock &lock_;
public:
    explicit GpuHeld(Lock &lock):lock_(lock) {lock_.lock();}
    ~GpuHeld() {lock_.unlock();}
    GpuHeld(const GpuHeld &)=delete;
    GpuHeld &operator=(const GpuHeld &)=delete;
};

/* How long something took, for describe(). */
struct GpuTimes {
    static constexpr uint32_t Below[]={50,200,1000,5000,UINT32_MAX};   /* us */
    uint32_t counts[5]={};                             /* since the start */
    uint32_t longest=0;                                /* us, since the last describe() */
    /* True when it is the longest yet. */
    bool add(uint32_t us)
    {
        unsigned i=0;
        while(us>=Below[i] && i<4)++i;
        __atomic_fetch_add(&counts[i],1u,__ATOMIC_RELAXED);
        return us>__atomic_load_n(&longest,__ATOMIC_RELAXED);
    }
};
#endif
