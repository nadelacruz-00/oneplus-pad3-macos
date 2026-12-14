// SPDX-License-Identifier: BSD-2-Clause-Patent
// Port-state adapter for the SM8750 DisplayPort models; no MMIO or mux writes.
#include <IOKit/IOService.h>
#include <IOKit/IOLib.h>
#include <Sm8750AdspContract.h>
#include "DpPort.h"
class Sm8750Dp : public IOService {
    OSDeclareDefaultStructors(Sm8750Dp)
    sm8750dp::PortState ports[sm8750dp::kPorts];
    static void event(void *ctx, const Sm8750PortEvent *raw) {
        auto *self = static_cast<Sm8750Dp *>(ctx);
        auto e = sm8750dp::decodePortEvent(raw->data, raw->length);
        if (!e.valid) return;
        auto &state = self->ports[e.port];
        sm8750dp::portStep(state, e);
        auto plan = sm8750dp::plugPlan(state);
        self->setProperty("HPD", state.hpd ? kOSBooleanTrue : kOSBooleanFalse);
        self->setProperty("AltMode", state.dp ? kOSBooleanTrue : kOSBooleanFalse);
        self->setProperty("LaneCount", plan.lanes, 32);
        self->setProperty("Orientation", state.orientation, 32);
        auto mux = sm8750dp::wcdPlan(state.dp, plan.usb3, state.orientation);
        self->setProperty("SBUPlanValid", (mux.valid && (!state.dp || plan.drive)) ? kOSBooleanTrue : kOSBooleanFalse);
    }
public:
    bool start(IOService *provider) override {
        if (!IOService::start(provider)) return false;
        static const Sm8750PortClient client = {event};
        if (sm8750_port_events(&client, this) < 0) return false;
        retain(); // PortEvents has no unregister API; callback owner is resident.
        registerService();
        return true;
    }
};
OSDefineMetaClassAndStructors(Sm8750Dp, IOService)
