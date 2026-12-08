// SPDX-License-Identifier: BSD-2-Clause-Patent
// Retina vector template NSImage renderer for the ErhaiStatus menu bar item.
#import <AppKit/AppKit.h>
#import "StatusPrefs.h"
#import "SystemMetrics.h"

NS_ASSUME_NONNULL_BEGIN

@interface ErhaiMenuBarRenderer : NSObject

- (instancetype)init;

// Computes a deduplication key for the current bar state; if unchanged from
// lastSignature, callers can skip regenerating the menu bar image.
- (NSString *)signatureForPrefs:(ErhaiStatusPrefs)prefs
                            cpu:(ErhaiCpuSample)cpu
                         memory:(ErhaiMemSample)mem
                        network:(ErhaiNetSample)net
                          power:(ErhaiPowerSample)power;

- (NSImage *)renderImageForPrefs:(ErhaiStatusPrefs)prefs
                             cpu:(ErhaiCpuSample)cpu
                          memory:(ErhaiMemSample)mem
                         network:(ErhaiNetSample)net
                           power:(ErhaiPowerSample)power;

@end

NS_ASSUME_NONNULL_END
