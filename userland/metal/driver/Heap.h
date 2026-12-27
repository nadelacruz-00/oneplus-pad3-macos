// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#import "Memory.h"

NS_ASSUME_NONNULL_BEGIN

// One allocation that buffers and textures are placed in, by the heap or by its client.
@interface AdrenoHeap : _MTLHeap <MTLHeapSPI> {
@public
    AdrenoMemory *_memory;
    std::atomic<uint64_t> _retainer;                   // as in AdrenoResource
}
- (nullable instancetype)initWithDevice:(AdrenoDevice *)device descriptor:(MTLHeapDescriptor *)descriptor;

- (void)vacate:(AdrenoResource *)resource;             // others may have its place from here on
@end

NS_ASSUME_NONNULL_END
