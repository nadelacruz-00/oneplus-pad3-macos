// SPDX-License-Identifier: BSD-2-Clause-Patent
// The service AapMicService.h describes.
#include <IOKit/IOLib.h>
#include <IOKit/IOUserClient.h>
#include <sys/kauth.h>
#include "AapMicService.h"
#include "ErhaiBtUartIrq.h"

using namespace sm8750bt;

class ErhaiAapMicUserClient : public IOUserClient {
  OSDeclareDefaultStructors(ErhaiAapMicUserClient)
  ErhaiAapMic *fMic = nullptr;

 public:
  bool start(IOService *provider) override;
  void stop(IOService *provider) override;
  IOReturn clientClose() override;
  IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments *args, IOExternalMethodDispatch *dispatch, OSObject *target,
                          void *reference) override;
};

OSDefineMetaClassAndStructors(ErhaiAapMic, IOService)
OSDefineMetaClassAndStructors(ErhaiAapMicUserClient, IOUserClient)

ErhaiAapMic *ErhaiAapMic::publish(IOService *owner, ErhaiBtUartIrq *wake)
{
  ErhaiAapMic *mic = OSTypeAlloc(ErhaiAapMic);
  if (!mic) return nullptr;
  if (mic->init()) {
    mic->fWake = wake;
    mic->fLock = IOLockAlloc();
    mic->fQueue = static_cast<AapMicQueue *>(IOMallocZeroData(sizeof(AapMicQueue)));
    if (mic->fLock && mic->fQueue && mic->attach(owner)) {
      mic->registerService();
      return mic;   // for as long as the driver, which never unloads
    }
  }
  mic->release();
  return nullptr;
}

void ErhaiAapMic::free()
{
  if (fQueue) IOFreeData(fQueue, sizeof(AapMicQueue));
  if (fLock) IOLockFree(fLock);
  IOService::free();
}

IOReturn ErhaiAapMic::newUserClient(task_t owningTask, void *securityID, UInt32 type, IOUserClient **handler)
{
  return newUserClient(owningTask, securityID, type, nullptr, handler);
}

IOReturn ErhaiAapMic::newUserClient(task_t owningTask, void *securityID, UInt32 type, OSDictionary *properties, IOUserClient **handler)
{
  constexpr uid_t kCoreaudiod = 202;   // _coreaudiod, the sound plug-ins' host
  if (!handler) return kIOReturnBadArgument;
  *handler = nullptr;
  const uid_t uid = kauth_cred_getuid(kauth_cred_get());
  if (uid != 0 && uid != kCoreaudiod) return kIOReturnNotPrivileged;
  ErhaiAapMicUserClient *client = OSTypeAlloc(ErhaiAapMicUserClient);
  if (!client) return kIOReturnNoMemory;
  if (!client->initWithTask(owningTask, securityID, type, properties) || !client->attach(this)) {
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

void ErhaiAapMic::takeExtra(AapMic &mic)
{
  if (!__atomic_load_n(&fExtraBytes, __ATOMIC_ACQUIRE)) return;
  IOLockLock(fLock);
  for (uint32_t i = 0; i < fExtraBytes; ++i) mic.extra[i] = fExtra[i];
  mic.extraBytes = fExtraBytes;
  __atomic_store_n(&fExtraBytes, 0u, __ATOMIC_RELEASE);
  IOLockUnlock(fLock);
}

void ErhaiAapMic::audio(const uint8_t *message, size_t bytes)
{
  IOLockLock(fLock);
  if (fOwner) fQueue->put(message, bytes);
  IOLockUnlock(fLock);
}

void ErhaiAapMic::update(const AapMic &mic)
{
  const uint64_t now[kAapMicStatusCount] = {mic.ready(), mic.state, mic.starts, mic.messages, 0, mic.longestGapUs,
                                            uint64_t(mic.refused) + mic.unanswered + mic.stalled, mic.lastAnswer};
  for (unsigned i = 0; i < kAapMicStatusCount; ++i)
    if (i != kAapMicDropped) __atomic_store_n(&fStatus[i], now[i], __ATOMIC_RELAXED);
}

void ErhaiAapMic::status(uint64_t *out)
{
  for (unsigned i = 0; i < kAapMicStatusCount; ++i) out[i] = __atomic_load_n(&fStatus[i], __ATOMIC_RELAXED);
  IOLockLock(fLock);
  out[kAapMicDropped] = fQueue->dropped;
  IOLockUnlock(fLock);
}

IOReturn ErhaiAapMic::record(void *client, bool on)
{
  IOLockLock(fLock);
  const bool mine = fOwner == client, busy = fOwner && !mine;
  if (!busy && on != mine) {
    fOwner = on ? client : nullptr;
    fQueue->clear();
    fQueue->dropped = 0;
    __atomic_store_n(&fWant, on, __ATOMIC_RELEASE);
  }
  IOLockUnlock(fLock);
  if (busy) return on ? kIOReturnExclusiveAccess : kIOReturnSuccess;
  fWake->kick();
  return kIOReturnSuccess;
}

IOReturn ErhaiAapMic::read(void *client, uint8_t *out, uint32_t *bytes)
{
  IOLockLock(fLock);
  const bool mine = fOwner == client;
  *bytes = mine ? uint32_t(fQueue->take(out, *bytes)) : 0u;
  if (*bytes || !mine) fEmptyReads = 0;
  // The program reads every 10 ms. Without audio for longer than usual, that is the clock for the tries on a silent link.
  const bool late = mine && !*bytes && ++fEmptyReads % 10u == 0;
  IOLockUnlock(fLock);
  if (late) fWake->kick();
  return mine ? kIOReturnSuccess : kIOReturnNotOpen;
}

IOReturn ErhaiAapMic::attempt(const uint8_t *body, uint32_t bytes)
{
  if (bytes < 6u || bytes > sizeof fExtra || body[0] != 0x58u || body[1] != 0u) return kIOReturnBadArgument;
  IOLockLock(fLock);
  const bool busy = fExtraBytes != 0;
  if (!busy) {
    for (uint32_t i = 0; i < bytes; ++i) fExtra[i] = body[i];
    __atomic_store_n(&fExtraBytes, bytes, __ATOMIC_RELEASE);
  }
  IOLockUnlock(fLock);
  if (busy) return kIOReturnBusy;
  fWake->kick();
  return kIOReturnSuccess;
}

void ErhaiAapMic::closed(void *client) { (void)record(client, false); }

bool ErhaiAapMicUserClient::start(IOService *provider)
{
  fMic = OSDynamicCast(ErhaiAapMic, provider);
  return fMic && IOUserClient::start(provider);
}

void ErhaiAapMicUserClient::stop(IOService *provider)
{
  if (fMic) fMic->closed(this);
  IOUserClient::stop(provider);
}

// Also when the program ends: IOUserClient::clientDied calls this.
IOReturn ErhaiAapMicUserClient::clientClose()
{
  if (fMic) fMic->closed(this);
  if (!isInactive()) terminate();
  return kIOReturnSuccess;
}

IOReturn ErhaiAapMicUserClient::externalMethod(uint32_t selector, IOExternalMethodArguments *args, IOExternalMethodDispatch *, OSObject *,
                                               void *)
{
  if (!args || !fMic || isInactive()) return kIOReturnNotOpen;
  switch (selector) {
  case 0:
    if (args->scalarOutputCount < kAapMicStatusCount) return kIOReturnBadArgument;
    fMic->status(args->scalarOutput);
    args->scalarOutputCount = kAapMicStatusCount;
    return kIOReturnSuccess;
  case 1:
    if (args->scalarInputCount != 1 || args->scalarInput[0] > 1) return kIOReturnBadArgument;
    return fMic->record(this, args->scalarInput[0] == 1);
  case 2:
    if (args->structureOutputDescriptor || !args->structureOutput) return kIOReturnBadArgument;
    return fMic->read(this, static_cast<uint8_t *>(args->structureOutput), &args->structureOutputSize);
  case 3:
    if (args->structureInputDescriptor || !args->structureInput) return kIOReturnBadArgument;
    return fMic->attempt(static_cast<const uint8_t *>(args->structureInput), args->structureInputSize);
  default: return kIOReturnUnsupported;
  }
}
