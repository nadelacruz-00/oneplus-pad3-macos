// SPDX-License-Identifier: BSD-2-Clause-Patent
// Origin: https://github.com/lenzhang/UniXNU-xiaomipad8pro commit 3365412ecd7bfe63fd7a7c83e309a25c8bec6119
// Copyright (c) 2026 Leo Zhang.
// The user client Apple's VideoToolbox paravirtualization support opens (type 0). Selectors: 0 buffers,
// 1/2 UUID register/deregister, 3 a message with up to 5 IOSurface IDs, 4 ready for messages again.
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOSharedDataQueue.h>
#include <IOKit/IOLib.h>
#include <libkern/c++/OSMetaClass.h>
#include <pexpert/pexpert.h>
#include <sys/errno.h>
#include <sys/sysctl.h>
#include <sys/proc.h>
#include <kern/task.h>
#include "Sm8750VideoVTContract.h"

extern "C" {
void *droidvm_vthost_client_open(void *transport, bool (*send)(void *, const uint8_t *, uint32_t), task_t task, int pid);
bool droidvm_vthost_available(void);
void droidvm_vthost_client_close(void *host);
int droidvm_vthost_message(void *host, const uint8_t *m, uint32_t n, const uint32_t *surfaces, unsigned surfaceCount);
int sm8750_video_vt_attach(void);
}

namespace {
constexpr uint32_t FirstSendBytes = 0x4000;       // the framework's first request
constexpr uint64_t MaxSendBytes = sm8750video::vtcontract::kMaxMessageBytes;    // a message's limit (a compressed frame and its attachments)
constexpr uint32_t QueueBytes = 256 * 1024;       // the host's messages waiting for the guest
constexpr uint32_t HeaderBytes = 48;              // the 'vtpv' atom
constexpr uint32_t MaxSurfaces = 5;
uint32_t droidvm_vtpv_stage;   // kern.sm8750_video_vt: 1 the sysctl registered, 2 the service published
}

class AppleVideoToolboxParavirtualizationDriver : public IOService {
    OSDeclareDefaultStructors(AppleVideoToolboxParavirtualizationDriver)
public:
    bool start(IOService *provider) override {
        if (!IOService::start(provider)) return false;
        setProperty("IOUserClientClass", "AppleVideoToolboxParavirtualizationUserClient");
        // The 27.3 support framework's guest gate matches this IOClass and then calls IOServiceOpen(type 0).
        // It does not read kern.hv_vmm_present or a guest boolean property.  Keep a diagnostic property so the
        // registry records exactly what this service implements; IOUserClientClass is consumed by IOServiceOpen.
        setProperty("sm8750-video-vt-guest-gate", "IOServiceMatching(AppleVideoToolboxParavirtualizationDriver)+IOServiceOpen(type=0)");
        IOLog("Sm8750Video: vt guest property published: gate=IOServiceMatching(AppleVideoToolboxParavirtualizationDriver)+IOServiceOpen(type=0), kern.hv_vmm_present untouched\n");
        // Synchronously: a process that writes kern.sm8750_video_vt finds the service as soon as the write returns.
        registerService(kIOServiceSynchronous);
        IOLog("Sm8750Video: vt service started: AppleVideoToolboxParavirtualizationDriver user-client AppleVideoToolboxParavirtualizationUserClient\n");
        return true;
    }
};
OSDefineMetaClassAndStructors(AppleVideoToolboxParavirtualizationDriver, IOService)

// The framework takes a message out of the queue, stops when it cannot place it, such as a reply nobody waits for any more, and
// says it is ready again (selector 4). enqueue() notifies only into an empty queue, so what is left has to be announced.
class Sm8750VideoVTQueue : public IOSharedDataQueue {
    OSDeclareDefaultStructors(Sm8750VideoVTQueue)
    const void *announced;   // the entry announceRest() told of last; null once more was sent
public:
    bool add(const uint8_t *bytes, uint32_t size)
    {
        announced = nullptr;
        return enqueue(const_cast<uint8_t *>(bytes), size);
    }
    // Once for each entry: a reader that could not take it, having no memory for it, would come back for it without end.
    void announceRest()
    {
        const void *next = peek();
        if (next && next != announced) sendDataAvailableNotification();
        announced = next;
    }
};
OSDefineMetaClassAndStructors(Sm8750VideoVTQueue, IOSharedDataQueue)

class AppleVideoToolboxParavirtualizationUserClient : public IOUserClient {
    OSDeclareDefaultStructors(AppleVideoToolboxParavirtualizationUserClient)
    typedef IOUserClient super;
    task_t owner;
    int ownerPid;
    char ownerName[32];
    IOLock *lock;
    IOBufferMemoryDescriptor *send;
    IOMemoryMap *sendMap;
    Sm8750VideoVTQueue *queue;
    IOMemoryMap *queueMap;
    uint64_t capacity;
    IOLock *sendLock;     // the queue has one producer at a time: the guest's thread and the host's workers both send
    void *host;
    uint8_t uuids[32][16];
    unsigned uuidCount;
    static bool sendToGuest(void *transport, const uint8_t *bytes, uint32_t size);

    IOReturn buffers(uint64_t size, uint64_t *out);
    IOReturn message(uint64_t length, const uint64_t *surfaces, unsigned count, uint64_t *status);
public:
    bool initWithTask(task_t task, void *token, UInt32 type, OSDictionary *properties) override;
    bool start(IOService *provider) override;
    IOReturn clientClose() override;
    void free() override;
    IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments *arguments, IOExternalMethodDispatch *dispatch,
                            OSObject *target, void *reference) override;
    IOReturn registerNotificationPort(mach_port_t port, UInt32 type, io_user_reference_t refCon) override;
};
OSDefineMetaClassAndStructors(AppleVideoToolboxParavirtualizationUserClient, IOUserClient)

// No entitlement at open, as in Apple's own driver: the sandbox's iokit-open rule for this class decides,
// and each IOSurface is reached only with this task's own rights (Sm8750VideoVTCallerSurface.h).
bool AppleVideoToolboxParavirtualizationUserClient::initWithTask(task_t task, void *token, UInt32 type, OSDictionary *properties) {
    if (type != 0 || !super::initWithTask(task, token, type, properties)) return false;
    owner = task;
    ownerPid = -1;
    strlcpy(ownerName,"?",sizeof ownerName);
    proc_t process = task ? (proc_t)get_bsdtask_info(task) : nullptr;
    if (process) {
        ownerPid = proc_pid(process);
        proc_name(ownerPid,ownerName,sizeof ownerName);
    }
    setProperty("sm8750-video-owner-pid",uint64_t(ownerPid),32);
    setProperty("sm8750-video-owner-name",ownerName);
    lock = IOLockAlloc();
    sendLock = IOLockAlloc();
    return lock && sendLock;
}

bool AppleVideoToolboxParavirtualizationUserClient::start(IOService *provider) {
    if (!super::start(provider)) return false;
    host = droidvm_vthost_client_open(this, sendToGuest, owner, ownerPid);
    return host != nullptr;
}

IOReturn AppleVideoToolboxParavirtualizationUserClient::clientClose() {
    IOLockLock(lock);
    void *closing = host;
    host = nullptr;
    droidvm_vthost_client_close(closing);
    IOLockUnlock(lock);
    if (!isInactive()) terminate();
    return kIOReturnSuccess;
}

void AppleVideoToolboxParavirtualizationUserClient::free() {
    if (host) { droidvm_vthost_client_close(host); host = nullptr; }
    OSSafeReleaseNULL(sendMap);
    OSSafeReleaseNULL(send);
    OSSafeReleaseNULL(queueMap);
    OSSafeReleaseNULL(queue);
    if (lock) IOLockFree(lock);
    if (sendLock) IOLockFree(sendLock);
    super::free();
}

// Selector 0: the send buffer at least `size` bytes (a new one, mapped anew, when it must grow; the framework stops using the
// old one as it takes the answer) and the queue, made and mapped once.
IOReturn AppleVideoToolboxParavirtualizationUserClient::buffers(uint64_t size, uint64_t *out) {
    if (size > MaxSendBytes) return kIOReturnNoMemory;
    size = size < FirstSendBytes ? FirstSendBytes : (size + page_size - 1) & ~uint64_t(page_size - 1);
    if (size > MaxSendBytes + page_size) return kIOReturnNoMemory;
    if (!queue) {
        Sm8750VideoVTQueue *made = OSTypeAlloc(Sm8750VideoVTQueue);
        IOMemoryDescriptor *memory = made && made->initWithCapacity(QueueBytes) ? made->getMemoryDescriptor() : nullptr;
        IOMemoryMap *map = memory ? memory->createMappingInTask(owner, 0, kIOMapAnywhere) : nullptr;
        OSSafeReleaseNULL(memory);
        if (!map) {
            OSSafeReleaseNULL(made);
            return kIOReturnNoMemory;
        }
        queueMap = map;
        IOLockLock(sendLock);
        queue = made;
        IOLockUnlock(sendLock);
    }
    if (!send || size > capacity) {
        IOBufferMemoryDescriptor *buffer =
            IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task, IOOptionBits(kIODirectionInOut) | IOOptionBits(kIOMemoryKernelUserShared),
                                                      size, page_size);
        IOMemoryMap *map = buffer ? buffer->createMappingInTask(owner, 0, kIOMapAnywhere) : nullptr;
        if (!map) {
            OSSafeReleaseNULL(buffer);
            return kIOReturnNoMemory;
        }
        OSSafeReleaseNULL(sendMap);
        OSSafeReleaseNULL(send);
        send = buffer;
        sendMap = map;
        capacity = size;
    }
    out[0] = capacity;
    out[1] = sendMap->getAddress();
    out[2] = queueMap->getAddress();
    return kIOReturnSuccess;
}

// Selector3 snapshots a bounded message and its IOSurface IDs, then dispatches
// to the native frontend without waiting for any guest reply.
IOReturn AppleVideoToolboxParavirtualizationUserClient::message(uint64_t length, const uint64_t *surfaces, unsigned count,
                                                               uint64_t *status) {
    if (!send || length < HeaderBytes || length > capacity || length > MaxSendBytes) {
        IOLog("Sm8750VideoVT V5c: send-event decision envelope-rejected status %08x\n",kIOReturnBadArgument);
        return kIOReturnBadArgument;
    }
    // The caller controls this shared mapping. Snapshot once and parse only the
    // private copy; a concurrent userspace mutation cannot change checked lengths.
    uint8_t *bytes = static_cast<uint8_t *>(IOMalloc(length));
    if (!bytes) { IOLog("Sm8750VideoVT V5c: send-event decision snapshot-no-memory status %08x\n",kIOReturnNoMemory);return kIOReturnNoMemory; }
    memcpy(bytes, send->getBytesNoCopy(), length);
    vtwire::Header checked;
    if (!vtwire::header(bytes, uint32_t(length), checked)) {
        IOLog("Sm8750VideoVT V5c: send-event decision header-rejected status %08x\n",kIOReturnBadArgument);
        IOFree(bytes, length); return kIOReturnBadArgument;
    }
    if (!sm8750video::vtcontract::message(bytes, uint32_t(length))) {
        IOLog("Sm8750VideoVT V5c: send-event request %llu decision atom-layout-rejected status %08x\n",checked.request,kIOReturnBadArgument);
        IOFree(bytes, length); return kIOReturnBadArgument;
    }
    bool owned = checked.type == vtwire::cc("decs") || checked.type == vtwire::cc("encs");
    for (unsigned i = 0; i < uuidCount; ++i) if (!memcmp(uuids[i], checked.uuid, 16)) owned = true;
    if (!owned) { IOLog("Sm8750VideoVT V5c: send-event request %llu decision uuid-rejected status %08x\n",checked.request,kIOReturnNotPermitted);IOFree(bytes, length); return kIOReturnNotPermitted; }
    uint32_t ids[MaxSurfaces];
    unsigned idCount = 0;
    for (; idCount < count && idCount < MaxSurfaces && surfaces[idCount]; ++idCount) ids[idCount] = uint32_t(surfaces[idCount]);
    const int rc = host ? droidvm_vthost_message(host, bytes, uint32_t(length), ids, idCount) : -1;
    if (!host || rc)
        IOLog("Sm8750VideoVT V5c: send-event request %llu flags %u decision %s status %d\n",checked.request,checked.flags,host?"host-transport-rejected":"host-closed",rc);
    IOFree(bytes, length);
    *status = uint64_t(int64_t(rc));
    return kIOReturnSuccess;
}

// A message to the guest, into its queue (whose notification wakes the framework's dequeue loop).
bool AppleVideoToolboxParavirtualizationUserClient::sendToGuest(void *transport, const uint8_t *bytes, uint32_t size) {
    auto *self = static_cast<AppleVideoToolboxParavirtualizationUserClient *>(transport);
    IOLockLock(self->sendLock);
    const bool sent = self->queue && self->queue->add(bytes, size);
    IOLockUnlock(self->sendLock);
    if (!sent) IOLog("Sm8750VideoVT V5a: transport DROP size %u\n", size);
    return sent;
}

IOReturn AppleVideoToolboxParavirtualizationUserClient::externalMethod(uint32_t selector, IOExternalMethodArguments *a,
                                                                       IOExternalMethodDispatch *, OSObject *, void *) {
    IOReturn result = kIOReturnUnsupported;
    IOLockLock(lock);
    switch (selector) {
    case 0:
        if (a->scalarInputCount != 1 || a->scalarOutputCount < 3) { result = kIOReturnBadArgument; break; }
        result = buffers(a->scalarInput[0], a->scalarOutput);
        if (!result) a->scalarOutputCount = 3;
        break;
    case 1: case 2:
        if (a->structureInputSize != 16 || !a->structureInput) { result = kIOReturnBadArgument; break; }
        { unsigned found = uuidCount;
          for (unsigned i = 0; i < uuidCount; ++i) if (!memcmp(uuids[i], a->structureInput, 16)) { found = i; break; }
          if (selector == 1) {
            if (found == uuidCount) {
              if (uuidCount == 32) { result = kIOReturnNoResources; break; }
              memcpy(uuids[uuidCount++], a->structureInput, 16);
            }
          } else {
            if (found == uuidCount) { result = kIOReturnBadArgument; break; }
            memcpy(uuids[found], uuids[--uuidCount], 16);
          }
          result = kIOReturnSuccess;
        }
        break;
    case 3:
        if (a->scalarInputCount < 1 || a->scalarInputCount > 1 + MaxSurfaces || a->scalarOutputCount < 1) {
            IOLog("Sm8750VideoVT V5c: send-event decision scalar-shape-rejected inputs %u outputs %u status %08x\n",a->scalarInputCount,a->scalarOutputCount,kIOReturnBadArgument);
            result = kIOReturnBadArgument;
            break;
        }
        result = message(a->scalarInput[0], a->scalarInput + 1, a->scalarInputCount - 1, a->scalarOutput);
        if (!result) a->scalarOutputCount = 1;
        break;
    case 4:
        IOLockLock(sendLock);
        if (queue) queue->announceRest();
        IOLockUnlock(sendLock);
        result = kIOReturnSuccess;
        break;
    }
    IOLockUnlock(lock);
    return result;
}

IOReturn AppleVideoToolboxParavirtualizationUserClient::registerNotificationPort(mach_port_t port, UInt32 type, io_user_reference_t) {
    if (type != 0) return kIOReturnBadArgument;
    IOLockLock(lock);
    IOReturn result = kIOReturnNotReady;
    if (!queue) {
        uint64_t out[3];
        result = buffers(FirstSendBytes, out);
    }
    if (queue) {
        queue->setNotificationPort(port);
        result = kIOReturnSuccess;
    }
    IOLockUnlock(lock);
    if(result)IOLog("Sm8750VideoVT V5a: notification type %u pid %d status %08x\n", type, ownerPid, result);
    return result;
}

// Publishes the service on IOResources, once.
static int publish(void) {
    if (droidvm_vtpv_stage != 1) return droidvm_vtpv_stage == 2 ? 0 : -1;
    if (!droidvm_vthost_available()) return -1;   // no codec to stand for: VideoToolbox keeps its own
    IOService *resources = IOService::getResourceService();
    AppleVideoToolboxParavirtualizationDriver *driver = OSTypeAlloc(AppleVideoToolboxParavirtualizationDriver);
    if (!driver || !resources || !driver->init() || !driver->attach(resources)) {
        OSSafeReleaseNULL(driver);
        return -1;
    }
    if (!driver->start(resources)) {
        driver->detach(resources);
        driver->release();
        return -1;
    }
    driver->release();
    droidvm_vtpv_stage = 2;
    return 0;
}

static IOLock *publishLock;

static int droidvm_vtpv_sysctl(struct sysctl_oid *oidp, void *, int, struct sysctl_req *req) {
    int value = int(droidvm_vtpv_stage);
    const int error = sysctl_handle_int(oidp, &value, 0, req);
    if (error || !req->newptr) return error;
    if (value != 1) return EINVAL;
    IOLockLock(publishLock);
    const int published = publish();
    IOLockUnlock(publishLock);
    return published ? EIO : 0;
}

static struct sysctl_oid droidvm_vtpv_oid;

// Registers the sysctl and, with sm8750-video-vt=1, publishes the service. The classes are registered at boot with the kernel's
// other C++ initialisers: registering them here (preModLoad, then postModLoad's kext lookup) took OSMetaClass's stalled-classes
// lock before the kext lock, the kext loader's reverse order, and deadlocked against a kext loading at the same time.
int sm8750_video_vt_attach(void) {
    if (droidvm_vtpv_stage) return -1;
    droidvm_vtpv_stage = 1;
    if (!(publishLock = IOLockAlloc())) return -1;
    droidvm_vtpv_oid.oid_parent = &sysctl__kern_children;
    droidvm_vtpv_oid.oid_number = OID_AUTO;
    // CTLFLAG_OID2: the structure carries oid_descr and oid_version (SYSCTL_OID sets it; arm64 panics without it).
    droidvm_vtpv_oid.oid_kind = int(CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_OID2);
    droidvm_vtpv_oid.oid_name = "sm8750_video_vt";
    droidvm_vtpv_oid.oid_handler = droidvm_vtpv_sysctl;
    droidvm_vtpv_oid.oid_fmt = "I";
    droidvm_vtpv_oid.oid_descr = "VideoToolbox paravirtualization: 1 classes registered, 2 service published; write 1 to publish";
    droidvm_vtpv_oid.oid_version = SYSCTL_OID_VERSION;
    sysctl_register_oid(&droidvm_vtpv_oid);
    uint32_t enabled = 0;
    PE_parse_boot_argn("sm8750-video-vt", &enabled, sizeof enabled);
    return enabled ? publish() : 0;
}
