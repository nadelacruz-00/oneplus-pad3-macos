// SPDX-License-Identifier: BSD-2-Clause-Patent
// The class the system finds by the accelerator's MetalPluginClassName. IOGPU.framework loads this bundle, makes one for each
// accelerator and gives Metal the device its initializer returns.
#import "Device.h"

#include <os/log.h>
#include <stdlib.h>

__attribute__((visibility("default")))
@interface TurnipMetalDevice : IOGPUMetalDevice
- (id)initWithAcceleratorPort:(io_service_t)port;
@end

namespace {

// Core Animation asks its settings and not the device whether to compress the surfaces it makes. The display reads the compositor's
// compressed; an application's stay in plain rows, which the CPU reads as well.
void keepApplicationSurfacesPlain() {
    if (!strcmp(getprogname(), "WindowServer")) return;
    CFPreferencesSetAppValue(CFSTR("CAEnableFramebufferCompression"), kCFBooleanFalse, kCFPreferencesCurrentApplication);
    CFPreferencesSetAppValue(CFSTR("CAEnableIOSurfaceCompression"), kCFBooleanFalse, kCFPreferencesCurrentApplication);
}

}  // namespace

@implementation TurnipMetalDevice

- (id)initWithAcceleratorPort:(io_service_t)port {
    static AdrenoDevice *device;
    static NSMutableArray *shells = [NSMutableArray array];
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        keepApplicationSurfacesPlain();
        device = [[AdrenoDevice alloc] initWithAccelerator:port];
        if (!device) os_log_error(OS_LOG_DEFAULT, "Adreno Metal: no device in %{public}s", getprogname());
    });
    // The superclass has no user client to open, and its dealloc would close one, so this object is never let go.
    @synchronized(shells) { [shells addObject:self]; }
    return (id)device;
}

@end
