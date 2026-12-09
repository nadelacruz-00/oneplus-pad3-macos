// SPDX-License-Identifier: BSD-2-Clause-Patent
#import <AppKit/AppKit.h>
#import <IOKit/IOKitLib.h>
#include "Sm8750CameraABI.h"
@interface CameraClient : NSObject
@property(nonatomic, readonly) kern_return_t lastError;
- (BOOL)open;
- (BOOL)status:(Sm8750CameraFrameInfo *)info;
- (BOOL)start:(unsigned)sensor;
- (NSBitmapImageRep *)frame;
- (void)close;
@end
