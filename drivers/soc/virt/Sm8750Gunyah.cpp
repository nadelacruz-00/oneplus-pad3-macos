// SPDX-License-Identifier: BSD-2-Clause-Patent
// Virtual machines from XNU at EL1 through the stock Gunyah hypervisor and its resource manager (RM). The specification is the
// Gunyah stack of linux-sm8750 e870203, drivers/virt/gunyah. GunyahRm is the transport, GunyahMachine the life cycle; here are the
// service and its user client, which runs the vCPUs (gunyah_vcpu.c). User space builds the guest and its devices.
#include <IOKit/IOKitKeys.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>

#include "GunyahMachine.h"
#include "Sm8750GunyahClient.h"

extern "C" bool sched_every_thread_has_a_cpu(void);   // osfmk/kern/sched_prim.h

using namespace gunyah;

// ------------------------------------------------------------------------------------------------------------------- service
class Sm8750Gunyah final : public IOService {
  OSDeclareFinalStructors(Sm8750Gunyah);

 public:
  bool start(IOService *provider) override;
  IOReturn setPowerState(unsigned long state, IOService *device) override;
  IOReturn newUserClient(task_t task, void *security, UInt32 type, OSDictionary *properties, IOUserClient **handler) override;
};
OSDefineMetaClassAndFinalStructors(Sm8750Gunyah, IOService);

class Sm8750GunyahClient final : public IOUserClient {
  OSDeclareFinalStructors(Sm8750GunyahClient);
  Machine machine;
  task_t owner;
  IOLock *lock;       // the machine's life cycle
  uint32_t running;   // vCPUs inside run()
  bool brief[Machine::kVcpus];   // the vCPU's last wait was over within kPollUs
  bool stopping, down;

  IOReturn create(uint64_t bytes, uint64_t address);
  IOReturn begin(uint64_t dtbOffset, uint64_t dtbBytes, IOMemoryDescriptor *image, uint64_t *vcpus);
  bool wait(const Vcpu &vcpu, bool &brief, uint32_t seen, uint64_t deadline);
  IOReturn run(uint64_t index, Sm8750GunyahEvent &e);
  IOReturn trapRun(void *index, void *event, void *, void *, void *, void *);
  IOReturn trapRing(void *label, void *, void *, void *, void *, void *);
  IOReturn halt();
  uint64_t how() const
  {
    return machine.exitType == kExitPlatformOff ? kSm8750GunyahExitOff
           : machine.exitType == kExitPlatformReset || machine.exitType == kExitSystemReset2 ? kSm8750GunyahExitReset
                                                                                             : kSm8750GunyahExitFailed;
  }

 public:
  bool initWithTask(task_t task, void *security, UInt32 type, OSDictionary *properties) override;
  void free() override;
  IOReturn clientClose() override;
  IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments *args, IOExternalMethodDispatch *, OSObject *, void *) override;
  IOExternalTrap *getTargetAndTrapForIndex(IOService **target, UInt32 index) override;
};
OSDefineMetaClassAndFinalStructors(Sm8750GunyahClient, IOUserClient);

bool Sm8750Gunyah::start(IOService *provider)
{
  if (!IOService::start(provider)) return false;
  IORegistryEntry *chosen = IORegistryEntry::fromPath("/chosen", gIODTPlane);
  OSObject *property = chosen ? chosen->copyProperty("gunyah-resource-manager") : nullptr;
  OSData *data = OSDynamicCast(OSData, property);
  const Registers id = hvc(kHypIdentify);
  const bool ok = (id.x[0] & kApiVersionMask) == kApiVersion && data &&
                  rm.start(static_cast<const uint8_t *>(data->getBytesNoCopy()), data->getLength());
  IOLog("Sm8750Gunyah: api 0x%llx, RM %s, VMID %u\n", id.x[0], ok ? "answers" : data ? "does not answer" : "not described", rm.self);
  OSSafeReleaseNULL(property);
  OSSafeReleaseNULL(chosen);
  if (!ok || sm8750power::join(this) != kIOReturnSuccess) return false;
  registerService();
  return true;
}

IOReturn Sm8750Gunyah::setPowerState(unsigned long state, IOService *)
{
  rm.setAsleep(state == sm8750power::kOff);
  return kIOPMAckImplied;
}

IOReturn Sm8750Gunyah::newUserClient(task_t task, void *security, UInt32 type, OSDictionary *properties, IOUserClient **handler)
{
  OSObject *entitled = IOUserClient::copyClientEntitlement(task, "com.apple.security.hypervisor");
  const bool may = entitled == kOSBooleanTrue;
  OSSafeReleaseNULL(entitled);
  if (!may) return kIOReturnNotPrivileged;
  if (type) return kIOReturnUnsupported;
  Sm8750GunyahClient *client = new Sm8750GunyahClient;
  if (!client) return kIOReturnNoMemory;
  if (!client->initWithTask(task, security, type, properties) || !client->attach(this)) {
    client->release();
    return kIOReturnError;
  }
  if (!client->start(this)) {
    client->detach(this);
    client->release();
    return kIOReturnError;
  }
  *handler = client;
  return kIOReturnSuccess;
}

bool Sm8750GunyahClient::initWithTask(task_t task, void *security, UInt32 type, OSDictionary *properties)
{
  if (!IOUserClient::initWithTask(task, security, type, properties)) return false;
  // IOKit's own lock would keep IOServiceClose waiting for a vCPU that only the close wakes.
  setProperty(kIOUserClientDefaultLockingKey, kOSBooleanFalse);
  owner = task;   // valid until clientClose(), which IOKit calls when the task dies
  lock = IOLockAlloc();
  return lock != nullptr;
}

void Sm8750GunyahClient::free()
{
  if (lock) IOLockFree(lock);
  IOUserClient::free();
}

IOReturn Sm8750GunyahClient::create(uint64_t bytes, uint64_t address)
{
  if (machine.ram.bytes || down) return kIOReturnBusy;
  IOReturn rc = machine.ram.allocate(bytes);
  if (rc == kIOReturnSuccess) rc = machine.ram.map(owner, address);
  if (rc != kIOReturnSuccess) machine.takeDown();
  return rc;
}

IOReturn Sm8750GunyahClient::begin(uint64_t dtbOffset, uint64_t dtbBytes, IOMemoryDescriptor *image, uint64_t *vcpus)
{
  if (!machine.ram.bytes || machine.vmid) return kIOReturnNotReady;
  // IOKit passes no more than a page without a descriptor, and wires any length of one, in a wait that nothing ends.
  constexpr uint64_t kMostImage = 64 << 20;
  if (!image || image->getLength() > kMostImage) return kIOReturnBadArgument;
  IOReturn rc = machine.image.allocate((image->getLength() + SM8750_GUNYAH_CHUNK - 1) & ~(SM8750_GUNYAH_CHUNK - 1));
  if (rc == kIOReturnSuccess) rc = machine.image.write(image);
  if (rc != kIOReturnSuccess) {   // a signal, perhaps: the caller may try again
    machine.image.free();
    machine.image = {};
    return rc;
  }
  rc = machine.boot(dtbOffset, dtbBytes);
  *vcpus = machine.vcpuCount;
  if (rc != kIOReturnSuccess) {
    down = true;
    machine.takeDown();
  }
  return rc;
}

// Until the vCPU has something to do; false after a signal. To block the thread and wake it costs more than many of the waits of a busy
// guest last, so it spins first, as KVM does (halt_poll_ns), while no other thread wants the CPU and if the last wait was short too: the
// vCPUs of an idle guest block at once.
bool Sm8750GunyahClient::wait(const Vcpu &vcpu, bool &brief, uint32_t seen, uint64_t deadline)
{
  constexpr uint32_t kPollUs = 200;   // KVM_HALT_POLL_NS_DEFAULT, arch/x86/include/asm/kvm_host.h
  uint64_t limit;
  clock_interval_to_deadline(kPollUs, kMicrosecondScale, &limit);
  rm.follow(vcpu.line);
  bool over = false;
  for (uint64_t now = mach_absolute_time(); brief && !over && now < limit && sched_every_thread_has_a_cpu(); now = mach_absolute_time())
    over = vcpu.line->now() != seen || (deadline && now >= deadline);
  if (!over) {
    sm8750CpuQosEnd(idlePort, idle);
    over = vcpu.line->wait(seen, deadline);
    sm8750CpuQosBegin(idlePort, idle);
  }
  brief = mach_absolute_time() < limit;
  return over;
}

IOReturn Sm8750GunyahClient::run(uint64_t index, Sm8750GunyahEvent &e)
{
  IOLockLock(lock);
  if (index >= machine.vcpuCount || (running & 1u << index)) {
    const bool over = stopping || down;
    e.event = kSm8750GunyahEventExit;
    e.value = how();
    IOLockUnlock(lock);
    return over ? kIOReturnSuccess : kIOReturnBadArgument;
  }
  running |= 1u << index;
  IOLockUnlock(lock);

  const Vcpu &vcpu = machine.vcpus[index];
  sm8750CpuQosBegin(idlePort, idle);
  uint64_t resume = e.value;
  IOReturn rc = kIOReturnSuccess;
  e.event = kSm8750GunyahEventNone;
  for (;;) {
    // Taken before the hypercall: an interrupt that comes on its way out ends the wait below at once.
    const uint32_t seen = vcpu.line->now();
    if (__atomic_load_n(&stopping, __ATOMIC_ACQUIRE) || machine.status != kRunning) {
      e.event = kSm8750GunyahEventExit;
      break;
    }
    const Registers r = hvc(kVcpuRun, vcpu.cap, resume);
    // Preempted, or waiting for another vCPU: the way out to user space lets the scheduler and signals have their turn.
    if (r.x[0] == kRetry) break;
    if (r.x[0] != kOk) {
      // The RM stops the vCPUs of an exiting machine before its notification arrives; Linux waits 500 ms for it.
      uint64_t deadline;
      clock_interval_to_deadline(500, kMillisecondScale, &deadline);
      bool aborted = false;
      for (uint32_t last = seen; !aborted && machine.status == kRunning && mach_absolute_time() < deadline; last = vcpu.line->now())
        aborted = !vcpu.line->wait(last, deadline);
      if (aborted) break;
      if (machine.status == kRunning) {
        IOLog("Sm8750Gunyah: vCPU %llu: %lld\n", index, int64_t(r.x[0]));
        rc = kIOReturnDeviceError;
        break;
      }
      continue;
    }
    resume = 0;
    if (r.x[1] == kMmioRead || r.x[1] == kMmioWrite) {
      e = {uint64_t(r.x[1] == kMmioRead ? kSm8750GunyahEventRead : kSm8750GunyahEventWrite), r.x[2], r.x[3], r.x[4]};
      break;
    }
    if (r.x[1] == kReady || r.x[1] == kBlocked) break;
    uint64_t deadline = 0;
    if (r.x[1] == kExpectsWakeupOrTimeout) {
      // In ticks of the system counter, which XNU's clock is not.
      uint64_t count, hz;
      asm volatile("isb\n mrs %0, cntvct_el0\n mrs %1, cntfrq_el0" : "=r"(count), "=r"(hz));
      if (r.x[4] <= count) continue;
      const uint64_t left = r.x[4] - count;
      uint64_t interval;
      nanoseconds_to_absolutetime(left / hz * NSEC_PER_SEC + left % hz * NSEC_PER_SEC / hz, &interval);
      clock_absolutetime_interval_to_deadline(interval, &deadline);
    } else if (r.x[1] != kExpectsWakeup && r.x[1] != kPoweredOff && r.x[1] != kSystemReset) {
      IOLog("Sm8750Gunyah: vCPU %llu: state %llu\n", index, r.x[1]);
      rc = kIOReturnUnsupported;
      break;
    }
    if (!wait(vcpu, brief[index], seen, deadline)) break;
  }
  sm8750CpuQosEnd(idlePort, idle);

  IOLockLock(lock);
  if (e.event == kSm8750GunyahEventNone) e.value = resume;
  else if (e.event == kSm8750GunyahEventExit) e.value = how();
  running &= ~(1u << index);
  if (!running) IOLockWakeup(lock, &running, false);
  IOLockUnlock(lock);
  return rc;
}

IOReturn Sm8750GunyahClient::trapRun(void *index, void *event, void *, void *, void *, void *)
{
  Sm8750GunyahEvent e;
  const user_addr_t at = user_addr_t(event);
  if (copyin(at, &e, sizeof e)) return kIOReturnVMError;
  const IOReturn rc = run(uint64_t(index), e);
  return copyout(&e, at, sizeof e) ? kIOReturnVMError : rc;
}

IOReturn Sm8750GunyahClient::trapRing(void *label, void *, void *, void *, void *, void *)
{
  IOReturn rc = kIOReturnNotFound;
  IOLockLock(lock);
  if (stopping) rc = kIOReturnSuccess;   // a device may finish its last request while the machine goes: the interrupt has nobody to go to
  for (unsigned i = 0; !stopping && i < machine.bellCount; ++i)
    if (machine.bells[i].label == uint64_t(label)) rc = hvc(kBellSend, machine.bells[i].cap, 1).x[0] == kOk ? kIOReturnSuccess : kIOReturnDeviceError;
  IOLockUnlock(lock);
  return rc;
}

IOExternalTrap *Sm8750GunyahClient::getTargetAndTrapForIndex(IOService **target, UInt32 index)
{
  static IOExternalTrap traps[kSm8750GunyahTraps] = {{nullptr, static_cast<IOTrap>(&Sm8750GunyahClient::trapRun)},
                                                     {nullptr, static_cast<IOTrap>(&Sm8750GunyahClient::trapRing)}};
  *target = this;
  return index < kSm8750GunyahTraps ? &traps[index] : nullptr;
}

IOReturn Sm8750GunyahClient::halt()
{
  IOLockLock(lock);
  __atomic_store_n(&stopping, true, __ATOMIC_RELEASE);
  for (unsigned i = 0; i < machine.vcpuCount; ++i) machine.vcpus[i].line->kick();
  while (running) IOLockSleep(lock, &running, THREAD_UNINT);
  const bool back = down || machine.takeDown();
  down = true;
  IOLockUnlock(lock);
  return back ? kIOReturnSuccess : kIOReturnError;
}

IOReturn Sm8750GunyahClient::clientClose()
{
  halt();
  terminate();
  return kIOReturnSuccess;
}

IOReturn Sm8750GunyahClient::externalMethod(uint32_t selector, IOExternalMethodArguments *args, IOExternalMethodDispatch *, OSObject *,
                                            void *)
{
  static constexpr struct {
    uint8_t in, out;
    bool structure;
  } shape[kSm8750GunyahMethods] = {{2, 0, false}, {2, 1, true}, {0, 0, false}};
  if (selector >= kSm8750GunyahMethods || args->scalarInputCount != shape[selector].in || args->scalarOutputCount != shape[selector].out ||
      (args->structureInputSize || args->structureInputDescriptor) != shape[selector].structure || args->structureOutputSize ||
      args->structureOutputDescriptor || args->asyncWakePort)
    return kIOReturnBadArgument;
  const uint64_t *in = args->scalarInput;
  uint64_t *out = args->scalarOutput;
  if (selector == kSm8750GunyahStop) return halt();
  IOReturn rc = kIOReturnNotReady;
  IOLockLock(lock);
  if (!stopping) rc = selector == kSm8750GunyahCreate ? create(in[0], in[1]) : begin(in[0], in[1], args->structureInputDescriptor, out);
  IOLockUnlock(lock);
  return rc;
}

extern "C" int native_kext_start(void *, void *) { return 0; }
extern "C" int native_kext_stop(void *, void *) { return 0; }
