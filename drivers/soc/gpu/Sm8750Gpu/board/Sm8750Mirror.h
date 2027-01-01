// SPDX-License-Identifier: BSD-2-Clause-Patent
// WindowServer's virtual display copies an IOSurface through IOSurfaceAccelerator even when no physical output scales it.
#pragma once
#include "Adreno830Mirror.h"
#include <sys/kernel_types.h>

extern "C" {
proc_t current_proc(void);
int csproc_get_platform_binary(proc_t);
const char *cs_identity_get(proc_t);
}

// IOSurface.kext, as in NativeGopDisplay::framePixels. Accept only a single RGB image.
uint32_t mirrorFormat(const OSObject *) __asm("__ZNK9IOSurface14getPixelFormatEv");
uint64_t mirrorWidth(const OSObject *) __asm("__ZNK9IOSurface8getWidthEv");
uint64_t mirrorHeight(const OSObject *) __asm("__ZNK9IOSurface9getHeightEv");
uint64_t mirrorBase(const OSObject *) __asm("__ZNK9IOSurface13getBaseOffsetEv");
uint64_t mirrorPitch(const OSObject *) __asm("__ZNK9IOSurface14getBytesPerRowEv");
uint32_t mirrorPlanes(const OSObject *) __asm("__ZNK9IOSurface13getPlaneCountEv");
uint64_t mirrorPlaneOffset(const OSObject *, uint32_t) __asm("__ZNK9IOSurface14getPlaneOffsetEj");
uint64_t mirrorPlanePitch(const OSObject *, uint32_t) __asm("__ZNK9IOSurface19getPlaneBytesPerRowEj");
uint64_t mirrorPlaneWidth(const OSObject *, uint32_t) __asm("__ZNK9IOSurface13getPlaneWidthEj");
uint64_t mirrorPlaneHeight(const OSObject *, uint32_t) __asm("__ZNK9IOSurface14getPlaneHeightEj");
uint64_t mirrorElementBytes(const OSObject *, uint32_t) __asm("__ZNK9IOSurface23getPlaneBytesPerElementEj");
uint32_t mirrorElementWidth(const OSObject *, uint32_t) __asm("__ZNK9IOSurface20getPlaneElementWidthEj");
uint32_t mirrorElementHeight(const OSObject *, uint32_t) __asm("__ZNK9IOSurface21getPlaneElementHeightEj");
uint32_t mirrorCompression(const OSObject *, uint32_t) __asm("__ZNK9IOSurface25getCompressionTypeOfPlaneEj");

OSObject *mirrorEvent(task_t, uint32_t port) __asm("__ZN20IOSurfaceSharedEvent14retainFromTaskEP4taskj");
bool mirrorEventWait(OSObject *, unsigned long long value, unsigned long long deadline) __asm("__ZN20IOSurfaceSharedEvent13waitCompletedEyy");
void mirrorEventSignal(OSObject *, unsigned long long value) __asm("__ZN20IOSurfaceSharedEvent15signalCompletedEy");

static const char *mirrorLookup(MirrorSurface &s, task_t task, uint32_t id, uint32_t width, uint32_t height)
{
  OSObject *o = s.object = GpuSurfaceLookUp(task, id);
  if (!o) return "no such surface";
  s.format = mirrorFormat(o);
  if (mirrorWidth(o) != width || mirrorHeight(o) != height || mirrorPlanes(o) > 1) return "a surface's shape";
  s.memory = surfaceMemory(o);
  s.offset = surfaceOffset(o);
  s.bytes = surfaceBytes(o);
  switch (s.format) {
  case 0x26424741: s.format = 0x42475241; break; // &BGA
  case 0x266c3172: s.format = 0x6c313072; break; // &l1r
  case 0x26773372: s.format = 0x77333072; break; // &w3r
  case 0x42475241:
  case 0x6c313072:
  case 0x77333072:
  case 0x52476841:
    s.pixels = {mirrorBase(o), mirrorPitch(o), s.format == 0x52476841 ? 8u : 4u, 0, 0};
    return nullptr;
  default: return "a surface's format";
  }
  if (mirrorPlanes(o) != 1 || mirrorPlaneWidth(o, 0) != width || mirrorPlaneHeight(o, 0) != height ||
      mirrorElementBytes(o, 0) != 4 || mirrorElementWidth(o, 0) != 1 || mirrorElementHeight(o, 0) != 1 ||
      mirrorPlaneOffset(o, 0) >= s.bytes || s.bytes > GpuMemoryMaxBytes)
    return "a surface's plane";
  s.pixels = surfacePixels({mirrorPlaneOffset(o, 0), width, height, mirrorPlanePitch(o, 0), 4, 1, mirrorCompression(o, 0), 1, s.bytes});
  return nullptr;
}

static struct {
  uint64_t copied, failed, refused;
  const char *reason; // of the last refusal
} gMirror;

// WindowServer publishes the destination as soon as a request returns (CA::WindowServer::VirtualDisplay::clone_update). Its readers wait in
// the GPU driver for the jobs in line by then, so the request puts the picture there, and a thread waits for it and tells. Surfaces with
// shared events have those to wait for: the source may only be drawn after the request, which the thread then sends once its events came.
class IOSurfaceScalerClient final : public IOUserClient {
  OSDeclareFinalStructors(IOSurfaceScalerClient)
  task_t owner = nullptr; // until the client is closed
  IOLock *lock = nullptr;
  mach_port_t port = MACH_PORT_NULL; // once registered, until the client is freed
  MirrorJob *jobs = nullptr; // the first one is being done
  Adreno830Scaler scaler;
  static void entry(void *self, wait_result_t) { static_cast<IOSurfaceScalerClient *>(self)->work(); }
  void work();
  const char *look(MirrorJob &j);
  void send(MirrorJob &j);
public:
  bool prepare(task_t task) { owner = task; lock = IOLockAlloc(); return lock != nullptr; }
  bool start(IOService *provider) override;
  IOReturn registerNotificationPort(mach_port_t, UInt32, io_user_reference_t) override;
  IOReturn externalMethod(uint32_t, IOExternalMethodArguments *, IOExternalMethodDispatch *, OSObject *, void *) override;
  IOReturn clientClose() override;
  void free() override;
};
OSDefineMetaClassAndFinalStructors(IOSurfaceScalerClient, IOUserClient)

bool IOSurfaceScalerClient::start(IOService *provider)
{
  if (!IOUserClient::start(provider)) return false;
  thread_t thread;
  retain(); // the thread's
  if (kernel_thread_start(entry, this, &thread) != KERN_SUCCESS) {
    release();
    return false;
  }
  thread_deallocate(thread);
  return true;
}

IOReturn IOSurfaceScalerClient::registerNotificationPort(mach_port_t next, UInt32 type, io_user_reference_t)
{
  if (type) return kIOReturnBadArgument;
  IOLockLock(lock);
  const bool taken = owner && current_task() == owner && !port;
  if (taken) port = next;
  IOLockUnlock(lock);
  return taken ? kIOReturnSuccess : kIOReturnNotPermitted;
}

// Everything that can refuse a request is asked while WindowServer waits for the answer.
const char *IOSurfaceScalerClient::look(MirrorJob &j)
{
  const MirrorRequest &q = j.q;
  if (!q.callback) return "no callback";
  if (const char *why = mirrorGeometry(j)) return why;
  if (!port) return "no notification port";
  if (const char *why = mirrorLookup(j.to, owner, q.destination, q.targetWidth, q.targetHeight)) return why;
  if (!j.output.fill)
    if (const char *why = mirrorLookup(j.from, owner, q.source, q.width, q.height)) return why;
  if (const char *why = mirrorFormats(j)) return why;
  for (int i = 0; i < 2; i++)
    if (q.events[i].port && !(j.events[i] = mirrorEvent(owner, q.events[i].port))) return "no such event";
  static_assert(sizeof j.reference == sizeof(OSAsyncReference64));
  setAsyncReference64(j.reference, port, q.callback, q.context, owner);
  return nullptr;
}

// Under the lock.
void IOSurfaceScalerClient::send(MirrorJob &j)
{
  auto *device = GpuStarted();
  j.sent = true;
  j.status = device ? kIOReturnSuccess : kIOReturnNotReady;
  if (!j.status && !scaler.ready()) j.status = startScaler(device, scaler, "mirror");
  if (!j.status) j.status = mirrorSend(scaler, *device, j);
}

void IOSurfaceScalerClient::work()
{
  IOLockLock(lock);
  for (;;) {
    while (owner && !jobs) IOLockSleep(lock, &jobs, THREAD_UNINT);
    if (!jobs) break;
    MirrorJob &j = *jobs;
    IOLockUnlock(lock);
    const IOReturn status = mirrorRun(
        j, [](OSObject *event, uint64_t value) { mirrorEventWait(event, value, 0); },
        [this](MirrorJob &job) {
          IOLockLock(lock);
          send(job);
          IOLockUnlock(lock);
        },
        [this](uint64_t job) { return scaler.finish(job); }, mirrorEventSignal);
    __atomic_fetch_add(status ? &gMirror.failed : &gMirror.copied, 1, __ATOMIC_RELAXED);
    // QuartzCore's msr_transfer_complete(context, status, info). This waits while the port is full, and WindowServer, which empties it, may
    // be asking for the lock.
    io_user_reference_t info = j.q.info;
    sendAsyncResult64(j.reference, status, &info, 1);
    IOLockLock(lock);
    jobs = j.next;
    mirrorDone(&j);
  }
  IOLockUnlock(lock);
  release();
  thread_terminate(current_thread());
}

IOReturn IOSurfaceScalerClient::externalMethod(uint32_t selector, IOExternalMethodArguments *a, IOExternalMethodDispatch *, OSObject *, void *)
{
  // IOSurfaceAcceleratorCreate ignores a refused property (selector 10). Only TransformSurface has work for the GPU.
  if (selector != 1) return kIOReturnUnsupported;
  if (!a || a->scalarInputCount || a->scalarOutputCount || a->structureInputDescriptor || a->structureOutputDescriptor ||
      a->structureOutputSize || !a->structureInput || a->structureInputSize != sizeof(MirrorRequest)) return kIOReturnBadArgument;
  auto *job = new MirrorJob{};
  if (!job) return kIOReturnNoMemory;
  memcpy(&job->q, a->structureInput, sizeof job->q);
  IOLockLock(lock);
  const char *why = owner && current_task() == owner ? look(*job) : "another task";
  if (!why) {
    MirrorJob *before = jobs;
    while (before && before->next) before = before->next;
    if ((!before || before->sent) && !job->events[0] && !job->events[1] && scaler.room()) send(*job);
    (before ? before->next : jobs) = job;
    IOLockWakeup(lock, &jobs, true);
  }
  IOLockUnlock(lock);
  if (!why) return kIOReturnSuccess;
  __atomic_fetch_add(&gMirror.refused, 1, __ATOMIC_RELAXED);
  // Once for a run of them: WindowServer asks again with every frame.
  if (__atomic_exchange_n(&gMirror.reason, why, __ATOMIC_RELAXED) != why)
    sm8750_a830_note("mirror: refused for %s: options %#llx, %ux%u format %#x to %ux%u format %#x, events %#x %#x", why, job->q.options,
                     job->q.width, job->q.height, job->from.format, job->q.targetWidth, job->q.targetHeight, job->to.format,
                     job->q.events[0].port, job->q.events[1].port);
  mirrorDone(job);
  return kIOReturnUnsupported;
}

IOReturn IOSurfaceScalerClient::clientClose()
{
  IOLockLock(lock);
  owner = nullptr;
  // Nobody is left to signal what the thread waits for.
  for (MirrorJob *j = jobs; j; j = j->next)
    for (int i = 0; i < 2; i++)
      if (j->events[i]) mirrorEventSignal(j->events[i], j->q.events[i].wait);
  IOLockWakeup(lock, &jobs, true);
  IOLockUnlock(lock);
  terminate();
  return kIOReturnSuccess;
}

void IOSurfaceScalerClient::free()
{
  scaler.stop();
  if (port) releaseNotificationPort(port);
  if (lock) IOLockFree(lock);
  IOUserClient::free();
}

// IOSurfaceAcceleratorCreate (26C91) matches this class by name and opens type zero.
class AppleM2ScalerCSCDriver final : public IOService {
  OSDeclareFinalStructors(AppleM2ScalerCSCDriver)
public:
  bool start(IOService *provider) override;
  IOReturn newUserClient(task_t, void *, UInt32, OSDictionary *, IOUserClient **) override;
  bool serializeProperties(OSSerialize *) const override;
};
OSDefineMetaClassAndFinalStructors(AppleM2ScalerCSCDriver, IOService)

bool AppleM2ScalerCSCDriver::start(IOService *provider)
{
  if (!IOService::start(provider)) return false;
  registerService();
  return true;
}

bool AppleM2ScalerCSCDriver::serializeProperties(OSSerialize *s) const
{
  auto *self = const_cast<AppleM2ScalerCSCDriver *>(this);
  self->setProperty("Copied", gMirror.copied, 64);
  self->setProperty("Failed", gMirror.failed, 64);
  self->setProperty("Refused", gMirror.refused, 64);
  return IOService::serializeProperties(s);
}

IOReturn AppleM2ScalerCSCDriver::newUserClient(task_t task, void *security, UInt32 type, OSDictionary *properties, IOUserClient **out)
{
  *out = nullptr;
  if (type) return kIOReturnUnsupported;
  // Same render server as TurnipMetal's GpuUserClient.cpp. Never give a program a desktop queue.
  proc_t process = current_proc();
  const char *identity = process && csproc_get_platform_binary(process) ? cs_identity_get(process) : nullptr;
  if (task != current_task() || !identity || strcmp(identity, "com.apple.WindowServer")) return kIOReturnNotPermitted;
  auto *client = new IOSurfaceScalerClient;
  if (!client) return kIOReturnNoMemory;
  if (!client->initWithTask(task, security, type, properties) || !client->prepare(task) || !client->attach(this) || !client->start(this)) {
    if (client->getProvider()) client->detach(this);
    client->release();
    return kIOReturnNoResources;
  }
  *out = client;
  return kIOReturnSuccess;
}
