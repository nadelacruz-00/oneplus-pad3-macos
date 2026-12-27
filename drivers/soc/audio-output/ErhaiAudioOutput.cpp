// SPDX-License-Identifier: BSD-2-Clause-Patent
// Publish each built-in audio direction when the shared transport can accept it, and the external display while it plays sound.
#include <IOKit/IOService.h>
#include <IOKit/IOMessage.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <libkern/c++/OSBoolean.h>
#include <kern/thread_call.h>
#include "AudioPcm.h"

extern "C" int erhai_audio_devices_attach_mask(const Sm8750PcmTransport *, unsigned);
extern "C" void erhai_audio_display(const Sm8750PcmTransport *, const Sm8750PcmDisplay *);
class ErhaiAudioOutput : public IOService {
    OSDeclareDefaultStructors(ErhaiAudioOutput)
    IOLock *publishLock;
    thread_call_t publishCall;
    IONotifier *interest;
    static void publishLater(thread_call_param_t target, thread_call_param_t) {
        static_cast<ErhaiAudioOutput *>(target)->publishReady();
    }
    static IOReturn changed(void *target, void *, UInt32 type, IOService *, void *, vm_size_t) {
        auto *self = static_cast<ErhaiAudioOutput *>(target);
        if (type == kIOMessageServicePropertyChange) thread_call_enter(self->publishCall);
        return kIOReturnSuccess;
    }
    void publishReady() {
        IOLockLock(publishLock);
        IOService *provider = getProvider();
        unsigned mask = 0;
        if (provider && !provider->isInactive()) {
            if (provider->getProperty("PlaybackTransportReady") == kOSBooleanTrue) mask |= 1;
            if (provider->getProperty("CaptureTransportReady") == kOSBooleanTrue) mask |= 2;
        }
        const Sm8750PcmTransport *transport = mask ? sm8750_pcm_dsp() : nullptr;
        if (transport) {
            const int devices = erhai_audio_devices_attach_mask(transport, mask);
            setProperty("PublishedDirections", devices >= 0 ? unsigned(devices) : 0, 32);
            setProperty("FrontendStage", sm8750_audio_devices_stage(), 32);
        }
        Sm8750PcmDisplay display = {};
        const Sm8750PcmTransport *sound = sm8750_pcm_display(&display);
        erhai_audio_display(sound, &display);
        IOLockUnlock(publishLock);
    }
public:
    bool start(IOService *provider) override {
        if (!IOService::start(provider)) return false;
        publishLock = IOLockAlloc();
        if (!publishLock) return false;
        publishCall = thread_call_allocate_with_options(publishLater, this,
            THREAD_CALL_PRIORITY_KERNEL, THREAD_CALL_OPTIONS_ONCE);
        if (!publishCall) { IOLockFree(publishLock); return false; }
        interest = provider->registerInterest(gIOGeneralInterest, changed, this);
        if (!interest) { thread_call_free(publishCall); IOLockFree(publishLock); return false; }
        // Read after subscribing so a readiness transition cannot be lost.
        retain();
        publishReady();
        registerService();
        return true;
    }
};
OSDefineMetaClassAndStructors(ErhaiAudioOutput, IOService)
