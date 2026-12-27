// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#import "CommandBuffer.h"

NS_ASSUME_NONNULL_BEGIN

@interface AdrenoBlitEncoder : _MTLCommandEncoder <MTLBlitCommandEncoder>
- (instancetype)initWithCommandBuffer:(AdrenoCommandBuffer *)commandBuffer;
- (void)refuse:(SEL)method;
@end

NS_ASSUME_NONNULL_END
