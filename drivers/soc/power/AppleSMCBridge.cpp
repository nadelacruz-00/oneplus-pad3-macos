// SPDX-License-Identifier: BSD-2-Clause-Patent
// AppleSMC endpoint for powerd's charge limit and libSMC callers (such as
// PerfPowerServices): serves only CHLS (and reports zero enumerated keys on
// GET_KEY_FROM_INDEX) over selector 2. The tablet has no SMC and the kernel
// collection stands in for AppleSMC.kext, so ErhaiPower publishes AppleSMC
// and stock-named AppleSMCClient itself, gated on platform tasks holding
// both AppleSMC/soc-limit entitlements.
#include "AppleSMCBridge.h"
#include "SmcChargeLimit.h"
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <kern/task.h>
#include <libkern/c++/OSBoolean.h>
#include <libkern/c++/OSObject.h>

namespace {
bool holdsEntitlement(task_t task, const char *name) {
    OSObject *value = IOUserClient::copyClientEntitlement(task, name);
    const bool held = value == kOSBooleanTrue;
    OSSafeReleaseNULL(value);
    return held;
}
}

class AppleSMC : public IOService {
    OSDeclareDefaultStructors(AppleSMC)
    IOReturn openClient(task_t owningTask, void *securityID, UInt32 type, OSDictionary *properties,
                        IOUserClient **handler);
public:
    IOReturn newUserClient(task_t owningTask, void *securityID, UInt32 type, OSDictionary *properties,
                           IOUserClient **handler) override;
    IOReturn newUserClient(task_t owningTask, void *securityID, UInt32 type, IOUserClient **handler) override;
};
OSDefineMetaClassAndStructors(AppleSMC, IOService)

class AppleSMCClient : public IOUserClient {
    OSDeclareDefaultStructors(AppleSMCClient)
    AppleSMC *fOwner = nullptr;
public:
    bool start(IOService *provider) override;
    IOReturn clientClose() override;
    void free() override;
    IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments *args, IOExternalMethodDispatch *dispatch,
                            OSObject *target, void *reference) override;
};
OSDefineMetaClassAndStructors(AppleSMCClient, IOUserClient)

IOReturn AppleSMC::openClient(task_t owningTask, void *securityID, UInt32 type, OSDictionary *properties,
                              IOUserClient **handler) {
    if (!handler) return kIOReturnBadArgument;
    *handler = nullptr;
    const bool check = erhaipower::validSmcClientType(type) && owningTask;
    const bool soc = check && holdsEntitlement(owningTask, "com.apple.private.iokit.soc-limit");
    const bool smc = check && holdsEntitlement(owningTask, "com.apple.private.applesmc.user-access");
    const bool platform = check && task_get_platform_binary(owningTask) != 0;
    switch (erhaipower::smcOpenStatus(type, soc, smc, platform)) {
    case erhaipower::SmcOpenStatus::Allowed:
        break;
    case erhaipower::SmcOpenStatus::Unsupported:
        return kIOReturnUnsupported;
    case erhaipower::SmcOpenStatus::NotPrivileged:
    default:
        return kIOReturnNotPrivileged;
    }
    AppleSMCClient *client = OSTypeAlloc(AppleSMCClient);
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

IOReturn AppleSMC::newUserClient(task_t owningTask, void *securityID, UInt32 type, OSDictionary *properties,
                                 IOUserClient **handler) {
    return openClient(owningTask, securityID, type, properties, handler);
}

IOReturn AppleSMC::newUserClient(task_t owningTask, void *securityID, UInt32 type, IOUserClient **handler) {
    return openClient(owningTask, securityID, type, nullptr, handler);
}

bool AppleSMCClient::start(IOService *provider) {
    fOwner = OSDynamicCast(AppleSMC, provider);
    return fOwner && IOUserClient::start(provider);
}

IOReturn AppleSMCClient::clientClose() {
    __atomic_store_n(&fOwner, nullptr, __ATOMIC_RELEASE);
    if (!isInactive()) terminate();
    return kIOReturnSuccess;
}

void AppleSMCClient::free() {
    __atomic_store_n(&fOwner, nullptr, __ATOMIC_RELEASE);
    IOUserClient::free();
}

IOReturn AppleSMCClient::externalMethod(uint32_t selector, IOExternalMethodArguments *args, IOExternalMethodDispatch *,
                                        OSObject *, void *) {
    if (!args) return kIOReturnBadArgument;
    const erhaipower::SmcChargeState current = erhaipower::unpackSmcChargeState(erhai_power_charge_state());
    const erhaipower::SmcEndpointArgs request = {
        selector,
        args->structureInput,
        args->structureInputSize,
        args->structureOutput,
        args->structureOutputSize,
        args->scalarInputCount,
        args->scalarOutputCount,
        args->structureInputDescriptor != nullptr,
        args->structureOutputDescriptor != nullptr,
        !isInactive() && __atomic_load_n(&fOwner, __ATOMIC_ACQUIRE) != nullptr,
    };
    const erhaipower::SmcEndpointResult result =
        erhaipower::smcEndpointCall(request, current.limit, current.flags);
    if (result.status == erhaipower::SmcCallStatus::BadArgument) return kIOReturnBadArgument;
    if (result.status == erhaipower::SmcCallStatus::Unsupported) return kIOReturnUnsupported;
    if (result.apply) {
        if (!erhai_power_set_smc_charge_limit(result.value.limit, result.value.flags))
            return kIOReturnBadArgument;
    }
    args->structureOutputSize = result.outputSize;
    return kIOReturnSuccess;
}

extern "C" bool erhai_smc_start(IOService *owner) {
    if (!owner) return false;
    OSDictionary *match = IOService::serviceMatching("AppleSMC");
    IOService *existing = match ? IOService::copyMatchingService(match) : nullptr;
    OSSafeReleaseNULL(match);
    if (existing) {
        existing->release();
        return false;
    }
    AppleSMC *smc = OSTypeAlloc(AppleSMC);
    if (!smc || !smc->init()) {
        OSSafeReleaseNULL(smc);
        return false;
    }
    if (!smc->attach(owner)) {
        smc->release();
        return false;
    }
    smc->registerService();
    smc->release();
    return true;
}
