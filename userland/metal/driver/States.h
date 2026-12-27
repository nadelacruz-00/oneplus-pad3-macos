// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#import "Device.h"

NS_ASSUME_NONNULL_BEGIN

@interface AdrenoSampler : _MTLSamplerState {
@public
    uint32_t _slot;
}
- (instancetype)initWithDevice:(AdrenoDevice *)device descriptor:(MTLSamplerDescriptor *)descriptor;
- (uint32_t)slotWithLodMin:(float)min max:(float)max;  // for as long as this sampler exists
@end

@interface AdrenoDepthStencil : _MTLDepthStencilState
- (instancetype)initWithDevice:(AdrenoDevice *)device descriptor:(MTLDepthStencilDescriptor *)descriptor;
- (void)setIn:(VkCommandBuffer)commands;
@end

VkCompareOp compareOp(MTLCompareFunction);

NS_ASSUME_NONNULL_END
