// SPDX-License-Identifier: BSD-2-Clause-Patent
#import "States.h"

#include <algorithm>
#include <os/lock.h>
#include <vector>

namespace {

VkSamplerAddressMode addressMode(MTLSamplerAddressMode mode) {
    static constexpr VkSamplerAddressMode all[] = {
        VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE, VK_SAMPLER_ADDRESS_MODE_REPEAT,
        VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER,
    };
    return all[mode];
}

VkBorderColor borderColor(MTLSamplerDescriptor *descriptor) {
    const MTLSamplerAddressMode modes[] = {descriptor.sAddressMode, descriptor.tAddressMode, descriptor.rAddressMode};
    // Clamping to zero is a border of its own, whatever border colour the descriptor has.
    if (std::ranges::find(modes, MTLSamplerAddressModeClampToZero) != std::end(modes)) return VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
    switch (descriptor.borderColor) {
    case MTLSamplerBorderColorTransparentBlack: return VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
    case MTLSamplerBorderColorOpaqueBlack: return VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;
    case MTLSamplerBorderColorOpaqueWhite: return VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
    }
}

VkSamplerReductionMode reduction(MTLSamplerReductionMode mode) {
    switch (mode) {
    case MTLSamplerReductionModeWeightedAverage: return VK_SAMPLER_REDUCTION_MODE_WEIGHTED_AVERAGE;
    case MTLSamplerReductionModeMinimum: return VK_SAMPLER_REDUCTION_MODE_MIN;
    case MTLSamplerReductionModeMaximum: return VK_SAMPLER_REDUCTION_MODE_MAX;
    }
}

VkStencilOp stencilOp(MTLStencilOperation operation) { return VkStencilOp(operation); }
static_assert(int(MTLStencilOperationZero) == VK_STENCIL_OP_ZERO && int(MTLStencilOperationInvert) == VK_STENCIL_OP_INVERT &&
              int(MTLStencilOperationDecrementWrap) == VK_STENCIL_OP_DECREMENT_AND_WRAP);

VkStencilOpState stencilFace(MTLStencilDescriptor *face) {
    if (!face) return {VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_COMPARE_OP_ALWAYS, 0xff, 0xff, 0};
    return {
        .failOp = stencilOp(face.stencilFailureOperation),
        .passOp = stencilOp(face.depthStencilPassOperation),
        .depthFailOp = stencilOp(face.depthFailureOperation),
        .compareOp = compareOp(face.stencilCompareFunction),
        .compareMask = face.readMask,
        .writeMask = face.writeMask,
    };
}

}  // namespace

VkCompareOp compareOp(MTLCompareFunction function) { return VkCompareOp(function); }
static_assert(int(MTLCompareFunctionNever) == VK_COMPARE_OP_NEVER && int(MTLCompareFunctionLess) == VK_COMPARE_OP_LESS &&
              int(MTLCompareFunctionNotEqual) == VK_COMPARE_OP_NOT_EQUAL && int(MTLCompareFunctionAlways) == VK_COMPARE_OP_ALWAYS);

// Metal's third filter, which its public header does not name, is the cubic one.
static_assert(int(MTLSamplerMinMagFilterNearest) == VK_FILTER_NEAREST && int(MTLSamplerMinMagFilterLinear) == VK_FILTER_LINEAR &&
              shader::filterCubic == 2);

@implementation AdrenoSampler {
    AdrenoDevice *__unsafe_unretained _device;
    shader::SamplerState _state;
    os_unfair_lock _lock;
    struct Clamped {
        float min, max;
        uint32_t slot;
    };
    std::vector<Clamped> _clamped;
}

- (instancetype)initWithDevice:(AdrenoDevice *)device descriptor:(MTLSamplerDescriptor *)descriptor {
    if (!(self = [super initWithDevice:device samplerDescriptor:descriptor])) return nil;
    _device = device;
    _lock = OS_UNFAIR_LOCK_INIT;
    _state = {
        .minFilter = uint8_t(descriptor.minFilter),
        .magFilter = uint8_t(descriptor.magFilter),
        .mipmapMode = uint8_t(descriptor.mipFilter == MTLSamplerMipFilterLinear ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST),
        .addressU = uint8_t(addressMode(descriptor.sAddressMode)),
        .addressV = uint8_t(addressMode(descriptor.tAddressMode)),
        .addressW = uint8_t(addressMode(descriptor.rAddressMode)),
        .borderColor = uint8_t(borderColor(descriptor)),
        .compareOp = uint8_t(compareOp(descriptor.compareFunction)),
        .maxAnisotropy = uint8_t(std::clamp<NSUInteger>(descriptor.maxAnisotropy, 1, 16)),
        .unnormalized = !descriptor.normalizedCoordinates,
        .reduction = uint8_t(reduction(descriptor.reductionMode)),
        .mipmapped = descriptor.mipFilter != MTLSamplerMipFilterNotMipmapped,
        .lodMin = descriptor.lodMinClamp,
        .lodMax = descriptor.lodMaxClamp,
        .lodBias = descriptor.lodBias,
    };
    _slot = adreno::reserveSampler(device->_gpu, _state);
    if (!_slot) logRefusal(@"out of memory for descriptors");
    return _slot ? self : nil;
}

- (void)dealloc {
    if (_slot) adreno::releaseSlot(_device->_gpu, _slot);
    for (const Clamped &one : _clamped) adreno::releaseSlot(_device->_gpu, one.slot);
}

- (uint32_t)slotWithLodMin:(float)min max:(float)max {
    os_unfair_lock_lock(&_lock);
    const auto found = std::ranges::find_if(_clamped, [&](const Clamped &one) { return one.min == min && one.max == max; });
    uint32_t slot = found == _clamped.end() ? 0 : found->slot;
    if (!slot) {
        shader::SamplerState state = _state;
        state.lodMin = min;
        state.lodMax = max;
        slot = adreno::reserveSampler(_device->_gpu, state);
        if (slot) _clamped.push_back({min, max, slot});
        else logRefusal(@"out of memory for descriptors");
    }
    os_unfair_lock_unlock(&_lock);
    return slot;
}

- (MTLResourceID)gpuResourceID { return {_slot}; }
- (uint64_t)gpuHandle { return _slot; }

@end

@implementation AdrenoDepthStencil {
    bool _test, _write, _stencil;
    VkCompareOp _compare;
    VkStencilOpState _front, _back;
}

- (instancetype)initWithDevice:(AdrenoDevice *)device descriptor:(MTLDepthStencilDescriptor *)descriptor {
    if (!(self = [super initWithDevice:device depthStencilDescriptor:descriptor])) return nil;
    _compare = compareOp(descriptor.depthCompareFunction);
    _write = descriptor.depthWriteEnabled;
    _test = _write || _compare != VK_COMPARE_OP_ALWAYS;
    _front = stencilFace(descriptor.frontFaceStencil);
    _back = stencilFace(descriptor.backFaceStencil);
    const auto idle = [](const VkStencilOpState &face) {
        return face.compareOp == VK_COMPARE_OP_ALWAYS && face.passOp == VK_STENCIL_OP_KEEP && face.depthFailOp == VK_STENCIL_OP_KEEP;
    };
    _stencil = !idle(_front) || !idle(_back);
    return self;
}

- (void)setIn:(VkCommandBuffer)commands {
    vkCmdSetDepthTestEnable(commands, _test);
    vkCmdSetDepthWriteEnable(commands, _write);
    vkCmdSetDepthCompareOp(commands, _compare);
    vkCmdSetStencilTestEnable(commands, _stencil);
    if (!_stencil) return;
    const auto set = [&](VkStencilFaceFlags which, const VkStencilOpState &face) {
        vkCmdSetStencilOp(commands, which, face.failOp, face.passOp, face.depthFailOp, face.compareOp);
        vkCmdSetStencilCompareMask(commands, which, face.compareMask);
        vkCmdSetStencilWriteMask(commands, which, face.writeMask);
    };
    set(VK_STENCIL_FACE_FRONT_BIT, _front);
    set(VK_STENCIL_FACE_BACK_BIT, _back);
}

// A number for a state would be for commands that the GPU encodes.
- (NSUInteger)resourceIndex REFUSAL {
    logRefusal(@"a depth stencil state in an argument buffer");
    return 0;
}
- (MTLResourceID)gpuResourceID REFUSAL { return {self.resourceIndex}; }
- (NSUInteger)uniqueIdentifier REFUSAL { return self.resourceIndex; }

@end
