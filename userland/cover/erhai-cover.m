// SPDX-License-Identifier: BSD-2-Clause-Patent
// Pairs the keyboard cover over Bluetooth, so that it goes on typing off the tablet. Its advertisements name no service, so macOS does
// not list it as a keyboard; it advertises some five seconds after it was attached. Connected, macOS finds the keyboard, asks the user
// whether to pair it, and from then on connects it by itself.
#import <CoreBluetooth/CoreBluetooth.h>
#include <IOKit/IOKitLib.h>

// Bluetooth Core 5.4, Vol 3, Part C, Appendix A: scan_fast_period, the window of a scan the user started.
static const int64_t kScanSeconds = 31;

@interface Cover : NSObject <CBCentralManagerDelegate>
- (void)found:(io_iterator_t)services;
- (void)attachChanged;
@end

static void appeared(void *cover, io_iterator_t services) {
    [(__bridge Cover *)cover found:services];
}

static void message(void *cover, io_service_t service, natural_t type, void *argument) {
    (void)service, (void)type, (void)argument;
    [(__bridge Cover *)cover attachChanged];
}

@implementation Cover {
    CBCentralManager *central;
    CBPeripheral *peer;
    IONotificationPortRef port;
    io_service_t keyboard;
    io_object_t interest;
    bool attached;
}

- (instancetype)init {
    self = [super init];
    port = IONotificationPortCreate(kIOMainPortDefault);
    IONotificationPortSetDispatchQueue(port, dispatch_get_main_queue());
    io_iterator_t services = 0;
    IOServiceAddMatchingNotification(port, kIOFirstMatchNotification, IOServiceMatching("ErhaiKeyboard"), appeared, (__bridge void *)self,
                                     &services);
    [self found:services];
    return self;
}

- (void)found:(io_iterator_t)services {
    for (io_service_t service; (service = IOIteratorNext(services));) {
        keyboard = service;
        IOServiceAddInterestNotification(port, service, kIOGeneralInterest, message, (__bridge void *)self, &interest);
        [self attachChanged];
    }
}

- (void)attachChanged {
    const bool now = [CFBridgingRelease(IORegistryEntryCreateCFProperty(keyboard, CFSTR("erhai-keyboard-attached"), NULL, 0)) boolValue];
    if (now == attached) return;
    attached = now;
    if (!attached) return;
    // A tablet without a cover leaves Bluetooth alone.
    if (!central) central = [[CBCentralManager alloc] initWithDelegate:self queue:nil];
    [self scan];
}

- (void)scan {
    if (central.state != CBManagerStatePoweredOn) return;
    [central scanForPeripheralsWithServices:nil options:nil];
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, kScanSeconds * NSEC_PER_SEC), dispatch_get_main_queue(), ^{ [self->central stopScan]; });
}

- (void)centralManagerDidUpdateState:(CBCentralManager *)manager {
    (void)manager;
    if (attached) [self scan];
}

- (void)centralManager:(CBCentralManager *)manager didDiscoverPeripheral:(CBPeripheral *)p
     advertisementData:(NSDictionary<NSString *, id> *)data RSSI:(NSNumber *)rssi {
    (void)rssi;
    NSString *name = data[CBAdvertisementDataLocalNameKey] ?: p.name;
    // "OnePlus Pad 2 Pro Keyboard"; the same tablet is also sold as an OPPO.
    if (![name containsString:@" Pad "] || ![name hasSuffix:@"Keyboard"]) return;
    [manager stopScan];
    peer = p;
    [manager connectPeripheral:p options:nil];
}

- (void)centralManager:(CBCentralManager *)manager didConnectPeripheral:(CBPeripheral *)p {
    (void)manager, (void)p;
    NSLog(@"connected");
}

- (void)centralManager:(CBCentralManager *)manager didFailToConnectPeripheral:(CBPeripheral *)p error:(NSError *)error {
    (void)manager, (void)p;
    NSLog(@"could not connect: %@", error);
}
@end

int main(void) {
    @autoreleasepool {
        CFBridgingRetain([Cover new]);
        dispatch_main();
    }
}
