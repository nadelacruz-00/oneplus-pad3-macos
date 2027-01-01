// SPDX-License-Identifier: BSD-2-Clause-Patent
// Copyright (c) 2026 OnePlus Pad 2 Pro macOS Port Contributors.
// Minimal host-only IOKit/XNU shims for compiling and running the video driver's sources under sanitizers.
#pragma once
#include <chrono>
#include <condition_variable>
#include <cstdarg>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

using IOReturn = int32_t;
using kern_return_t = int32_t;
using wait_result_t = int;
using IOOptionBits = uint32_t;
using task_t = void *;
using thread_t = void *;
using thread_continue_t = void (*)(void *, wait_result_t);
using boolean_t = int;
using vm_offset_t = uintptr_t;
using vm_size_t = uintptr_t;
using addr64_t = uint64_t;
using IOByteCount = uint64_t;

constexpr IOReturn kIOReturnSuccess = 0;
constexpr IOReturn kIOReturnNoMemory = -536870211;
constexpr IOReturn kIOReturnNoResources = -536870210;
constexpr IOReturn kIOReturnBadArgument = -536870206;
constexpr IOReturn kIOReturnUnsupported = -536870201;
constexpr IOReturn kIOReturnNotPermitted = -536870174;
constexpr IOReturn kIOReturnNotReady = -536870184;
constexpr IOReturn kIOReturnNotFound = -536870160;
constexpr kern_return_t KERN_SUCCESS = 0;
constexpr int THREAD_UNINT = 0;
constexpr IOOptionBits kIODirectionOut = 2;
constexpr IOOptionBits kIODirectionInOut = 3;
constexpr IOOptionBits kIOMemoryKernelUserShared = 0x10000;
constexpr IOOptionBits kIOMapAnywhere = 1;
constexpr IOOptionBits kIOServiceSynchronous = 2;
constexpr uint64_t page_size = 16384;
constexpr IOOptionBits kIOMemoryMapperNone = 0x800;

static void *const kernel_task = nullptr;

#ifdef __x86_64__
// The drivers' cache maintenance, for this assembler: CTR_EL0 with its 64-byte lines, and nothing to clean.
__asm__(".macro mrs to, from\n mov $0x84448004, \\to\n.endm\n.macro dc op, at\n.endm\n.macro dsb kind\n.endm\n");
#endif

struct IOLock {
  std::mutex mtx;
  std::condition_variable cv;
};

inline IOLock *IOLockAlloc() { return new IOLock(); }
inline void IOLockFree(IOLock *l) { delete l; }
inline void IOLockLock(IOLock *l) { l->mtx.lock(); }
inline void IOLockUnlock(IOLock *l) { l->mtx.unlock(); }
inline void IOLockSleep(IOLock *l, void *, int)
{
  std::unique_lock<std::mutex> ul(l->mtx, std::adopt_lock);
  l->cv.wait(ul);
  ul.release();
}
inline void IOLockWakeup(IOLock *l, void *, bool) { l->cv.notify_all(); }
inline void IOSleep(uint32_t ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
inline void IOLog(const char *, ...) {}
inline void *IOMalloc(size_t n) { return std::malloc(n); }
inline void *IOMallocZero(size_t n) { return std::calloc(1, n); }
inline void IOFree(void *p, size_t) { std::free(p); }
inline bool PE_parse_boot_argn(const char *, void *v, int sz)
{
  if (v && sz == 4) { uint32_t zero = 0; std::memcpy(v, &zero, 4); }
  return false;
}

inline void clock_get_uptime(uint64_t *t)
{
  const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
    std::chrono::steady_clock::now().time_since_epoch()).count();
  *t = uint64_t(ns);
}
inline void absolutetime_to_nanoseconds(uint64_t t, uint64_t *ns) { *ns = t; }
inline thread_t current_thread() { return nullptr; }
inline void thread_set_thread_name(thread_t, const char *) {}
inline void thread_terminate(thread_t) {}
inline void thread_deallocate(thread_t) {}
inline kern_return_t kernel_thread_start(thread_continue_t fn, void *arg, thread_t *out)
{
  std::thread([fn, arg]() { fn(arg, 0); }).detach();
  if (out) *out = reinterpret_cast<thread_t>(1);
  return KERN_SUCCESS;
}

struct OSObject {
  virtual ~OSObject() = default;
  void retain() {}
  void release() { delete this; }
};
struct OSDictionary : OSObject {};

#define OSSafeReleaseNULL(p) do { if (p) { (p)->release(); (p) = nullptr; } } while (0)
#define OSDynamicCast(T, obj) dynamic_cast<T *>(obj)

struct IOMemoryMap : OSObject {
  void *addr = nullptr;
  uint64_t len = 0;
  uintptr_t getVirtualAddress() const { return reinterpret_cast<uintptr_t>(addr); }
  uint64_t getAddress() const { return getVirtualAddress(); }
  uint64_t getLength() const { return len; }
};

inline bool gRefuseNextMapping = false;   // createMappingInTask fails once, as with no room in the task

class IOMemoryDescriptor : public OSObject {
public:
  void *addr = nullptr;
  uint64_t len = 0;
  uint64_t getLength() const { return len; }
  IOReturn prepare(IOOptionBits = 0) { return kIOReturnSuccess; }
  IOReturn complete(IOOptionBits = 0) { return kIOReturnSuccess; }
  addr64_t getPhysicalSegment(IOByteCount, IOByteCount *, IOOptionBits) { return 0; }
  IOMemoryMap *createMappingInTask(task_t, uint64_t, IOOptionBits, uint64_t off = 0, uint64_t mapLen = 0)
  {
    if (gRefuseNextMapping) { gRefuseNextMapping = false; return nullptr; }
    auto *m = new IOMemoryMap();
    m->addr = static_cast<uint8_t *>(addr) + off;
    m->len = mapLen ? mapLen : len - off;
    return m;
  }
};

// IOService's matching, as Sm8750VideoVTCallerSurface.h uses it to find IOSurfaceRoot; the test defines
// IOSurface's members it calls (rootLookupSurface and the accessors).
struct IOService : OSObject {
  static OSDictionary *nameMatching(const char *) { return new OSDictionary(); }
  static IOService *copyMatchingService(OSDictionary *) { return new IOService(); }
  static IOService *getResourceService() { return nullptr; }
  const void *metaCast(const char *name) const { return std::strcmp(name, "IOSurfaceRoot") ? nullptr : this; }
  bool init() { return true; }
  virtual bool start(IOService *) { return true; }
  bool attach(IOService *) { return true; }
  void detach(IOService *) {}
  bool isInactive() const { return true; }
  bool terminate() { return true; }
  void registerService(IOOptionBits) {}
  template <class... Value> void setProperty(const char *, Value...) {}
};

// What Sm8750VideoVTParavirt.cpp, the user client, needs beyond that. A class's test makes its objects with hostMake_<class>().
class IOBufferMemoryDescriptor : public IOMemoryDescriptor {
  std::vector<uint8_t> bytes;
public:
  static IOBufferMemoryDescriptor *inTaskWithOptions(task_t, IOOptionBits, uint64_t size, uint64_t)
  {
    auto *d = new IOBufferMemoryDescriptor();
    d->bytes.assign(size, 0);
    d->addr = d->bytes.data();
    d->len = size;
    return d;
  }
  void *getBytesNoCopy() { return addr; }
};
using mach_port_t = unsigned;
// An entry is its size and its bytes. The queue does not wrap round: it is as long as a test needs.
struct IODataQueueMemory {
  uint32_t queueSize, head, tail;
  uint8_t queue[];
};
class IOSharedDataQueue : public OSObject {
  std::vector<uint8_t> bytes;
protected:
  IODataQueueMemory *dataQueue = nullptr;
  virtual void sendDataAvailableNotification() { ++notifications; }
public:
  static inline unsigned notifications = 0;
  bool initWithCapacity(uint32_t size)
  {
    bytes.assign(sizeof(IODataQueueMemory) + size, 0);
    dataQueue = reinterpret_cast<IODataQueueMemory *>(bytes.data());
    dataQueue->queueSize = size;
    return true;
  }
  IOMemoryDescriptor *getMemoryDescriptor()
  {
    auto *d = new IOMemoryDescriptor();
    d->addr = bytes.data();
    d->len = bytes.size();
    return d;
  }
  bool enqueue(void *data, uint32_t size)
  {
    IODataQueueMemory &q = *dataQueue;
    if (size > q.queueSize - q.tail || sizeof size > q.queueSize - q.tail - size) return false;
    std::memcpy(q.queue + q.tail, &size, sizeof size);
    std::memcpy(q.queue + q.tail + sizeof size, data, size);
    const bool empty = q.head == q.tail;
    q.tail += sizeof size + size;
    if (empty) sendDataAvailableNotification();   // IOSharedDataQueue.cpp: no notification while anything is left
    return true;
  }
  const void *peek() const { return dataQueue->head == dataQueue->tail ? nullptr : dataQueue->queue + dataQueue->head; }
  void setNotificationPort(mach_port_t) {}
};
using UInt32 = uint32_t;
using io_user_reference_t = uint64_t;
struct IOExternalMethodDispatch;
struct IOExternalMethodArguments {
  const uint64_t *scalarInput = nullptr;
  uint32_t scalarInputCount = 0;
  const void *structureInput = nullptr;
  uint32_t structureInputSize = 0;
  uint64_t *scalarOutput = nullptr;
  uint32_t scalarOutputCount = 0;
};
struct IOUserClient : IOService {
  virtual bool initWithTask(task_t, void *, UInt32, OSDictionary *) { return true; }
  virtual IOReturn clientClose() { return kIOReturnSuccess; }
  virtual void free() {}
  virtual IOReturn externalMethod(uint32_t, IOExternalMethodArguments *, IOExternalMethodDispatch *, OSObject *, void *)
  {
    return kIOReturnUnsupported;
  }
  virtual IOReturn registerNotificationPort(mach_port_t, UInt32, io_user_reference_t) { return kIOReturnUnsupported; }
};
// OSObject's allocator zeroes; out of line, as a compiler may take what is there before a constructor for undefined.
__attribute__((noinline)) inline void *hostZeroed(size_t n) { return std::calloc(1, n); }
#define OSDeclareDefaultStructors(name) \
public: \
  name(); \
  static void *operator new(size_t n) { return hostZeroed(n); } \
  static void operator delete(void *p) { std::free(p); } \
private:
#define OSDefineMetaClassAndStructors(name, super) \
  name::name() {} \
  OSObject *hostMake_##name() { return new name; }
#define OSTypeAlloc(name) (new name)

using proc_t = void *;
inline void *get_bsdtask_info(task_t) { return nullptr; }
inline int proc_pid(proc_t) { return 0; }
inline void proc_name(int, char *, int) {}
struct sysctl_req { bool newptr; };
struct sysctl_oid_list {};
struct sysctl_oid {
  sysctl_oid_list *oid_parent;
  int oid_number, oid_kind;
  const char *oid_name;
  int (*oid_handler)(sysctl_oid *, void *, int, sysctl_req *);
  const char *oid_fmt, *oid_descr;
  int oid_version;
};
inline sysctl_oid_list sysctl__kern_children;
constexpr int OID_AUTO = -1, SYSCTL_OID_VERSION = 1, CTLTYPE_INT = 2;
constexpr unsigned CTLFLAG_RW = 0xc0000000u, CTLFLAG_LOCKED = 0x00800000u, CTLFLAG_OID2 = 0x00400000u;
inline int sysctl_handle_int(sysctl_oid *, void *, int, sysctl_req *) { return 0; }
inline void sysctl_register_oid(sysctl_oid *) {}
