// SPDX-License-Identifier: BSD-2-Clause-Patent
#import <AppKit/AppKit.h>
#import <IOKit/IOKitLib.h>
#include "ErhaiCameraFocus.h"
@interface CameraClient : NSObject
@property(nonatomic, readonly) kern_return_t lastError;
@property(nonatomic) BOOL fixedLens;   // no autofocus
@property(nonatomic, readonly) const ErhaiFocus *focus;
@property(nonatomic, readonly) uint64_t focusNs;   // processor time autofocus has taken
- (BOOL)open;
- (BOOL)start:(unsigned)sensor;
- (NSBitmapImageRep *)frame;
- (BOOL)lens:(uint32_t)position state:(Sm8750CameraLiveLensState *)state;   // kSm8750CameraLensKeep: only read the state
- (void)close;
@end
