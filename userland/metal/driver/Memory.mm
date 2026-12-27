// SPDX-License-Identifier: BSD-2-Clause-Patent
#import "Memory.h"
#import "Heap.h"

#include <mach/mach.h>

namespace {

adreno::Storage storageFor(MTLResourceOptions options, const adreno::Limits &limits) {
    switch (storageMode(options)) {
    case MTLStorageModePrivate: return adreno::Storage::Private;
    case MTLStorageModeMemoryless: return adreno::Storage::Memoryless;
    // Clients read back what the GPU wrote, for which write combined memory is slow: it is only for those who ask for it. The GPU snoops
    // the CPU's caches for the rest, as it does for surfaces.
    case MTLStorageModeManaged:
    case MTLStorageModeShared:
        return limits.cachedMemory && !(options & MTLResourceCPUCacheModeWriteCombined) ? adreno::Storage::Cached : adreno::Storage::Shared;
    }
}

}  // namespace

@implementation AdrenoMemory {
    void (^_deallocator)(void *, NSUInteger);
    void *_bytes;                                      // the client's, and how many
    NSUInteger _length;
    MTLPurgeableState _purgeable;
}

- (instancetype)initWithDevice:(AdrenoDevice *)device tracked:(bool)tracked {
    if ((self = [super init])) {
        _device = device;
        _tracked = tracked;
        _purgeable = MTLPurgeableStateNonVolatile;
    }
    return self;
}

+ (instancetype)allocate:(NSUInteger)bytes
               alignment:(NSUInteger)alignment
                 options:(MTLResourceOptions)options
                 tracked:(bool)tracked
                  device:(AdrenoDevice *)device {
    AdrenoMemory *memory = [[self alloc] initWithDevice:device tracked:tracked];
    if (!adreno::allocate(device->_gpu, bytes, alignment, storageFor(options, device->_gpu->limits), &memory->_allocation)) {
        logRefusal([NSString stringWithFormat:@"%lu bytes of memory, with %llu in use", bytes, device->_allocatedBytes.load()]);
        return nil;
    }
    device->_allocatedBytes += memory->_allocation.bytes;
    memory->_memoryless = storageMode(options) == MTLStorageModeMemoryless;
    return memory;
}

+ (instancetype)noneYetOn:(AdrenoDevice *)device {
    AdrenoMemory *memory = [[self alloc] initWithDevice:device tracked:true];
    memory->_memoryless = true;
    return memory;
}

+ (instancetype)importSurface:(IOSurfaceRef)surface device:(AdrenoDevice *)device {
    AdrenoMemory *memory = [[self alloc] initWithDevice:device tracked:true];
    if (const kern_return_t failed = adreno::importSurface(device->_gpu, IOSurfaceGetID(surface), &memory->_allocation)) {
        logRefusal([NSString stringWithFormat:@"a surface of %zu bytes: %#x", IOSurfaceGetAllocSize(surface), failed]);
        return nil;
    }
    if (char *first = static_cast<char *>(IOSurfaceGetBaseAddressOfPlane(surface, 0)))
        memory->_allocation.contents = first - IOSurfaceGetOffsetOfPlane(surface, 0);
    memory->_surface = IOSurfaceRef(CFRetain(surface));
    return memory;
}

+ (instancetype)importBytes:(void *)bytes
                     length:(NSUInteger)length
                    tracked:(bool)tracked
                deallocator:(void (^)(void *, NSUInteger))deallocator
                     device:(AdrenoDevice *)device {
    AdrenoMemory *memory = [[self alloc] initWithDevice:device tracked:tracked];
    const uintptr_t offset = uintptr_t(bytes) & vm_page_mask;
    char *pages = static_cast<char *>(bytes) - offset;
    if (const kern_return_t failed = adreno::importPages(device->_gpu, pages, mach_vm_round_page(offset + length), &memory->_allocation)) {
        logRefusal([NSString stringWithFormat:@"%lu bytes of the client's: %#x", length, failed]);
        return nil;
    }
    memory->_allocation.offset = offset;
    memory->_allocation.address += offset;
    memory->_allocation.contents = bytes;
    memory->_bytes = bytes;
    memory->_length = length;
    memory->_deallocator = [deallocator copy];
    return memory;
}

- (void)dealloc {
    if (!_allocation.memory) return;
    adreno::free(_device->_gpu, _allocation);
    if (_surface) CFRelease(_surface);
    else if (!_bytes) _device->_allocatedBytes -= _allocation.bytes;
    if (_deallocator) _deallocator(_bytes, _length);
}

- (MTLPurgeableState)setPurgeableState:(MTLPurgeableState)state {
    static_assert(MTLPurgeableStateVolatile - MTLPurgeableStateNonVolatile == int(adreno::Purgeable::Volatile) &&
                  MTLPurgeableStateEmpty - MTLPurgeableStateNonVolatile == int(adreno::Purgeable::Empty));
    // Pages that are not the driver's are never taken away, nor those that the next memoryless texture will use.
    if (_surface || _bytes || _memoryless) return MTLPurgeableStateNonVolatile;
    if (state == MTLPurgeableStateKeepCurrent) {
        if (_purgeable != MTLPurgeableStateVolatile) return _purgeable;     // only what is volatile changes by itself
        state = MTLPurgeableStateVolatile;
    }
    const auto before = adreno::setPurgeable(_device->_gpu, _allocation, adreno::Purgeable(state - MTLPurgeableStateNonVolatile));
    // What was empty may still be: only asking again tells.
    _givenUp = state == MTLPurgeableStateNonVolatile && before == adreno::Purgeable::Empty &&
               adreno::setPurgeable(_device->_gpu, _allocation, adreno::Purgeable::Keep) != adreno::Purgeable::Keep;
    _purgeable = _givenUp ? MTLPurgeableStateEmpty : state;
    return MTLPurgeableState(MTLPurgeableStateNonVolatile + int(before));
}

@end

@implementation AdrenoResource

- (instancetype)initWithDevice:(AdrenoDevice *)device memory:(AdrenoMemory *)memory options:(MTLResourceOptions)options {
    if ((self = [super init])) {
        _device = device;
        _memory = memory;
        _options = options;
    }
    return self;
}

- (id<MTLDevice>)device { return _device; }
- (MTLStorageMode)storageMode { return storageMode(_options); }
- (MTLCPUCacheMode)cpuCacheMode {
    return MTLCPUCacheMode((_options & MTLResourceCPUCacheModeMask) >> MTLResourceCPUCacheModeShift);
}
- (MTLResourceOptions)resourceOptions { return _options; }
- (MTLResourceOptions)unfilteredResourceOptions { return _options; }
- (MTLHazardTrackingMode)hazardTrackingMode {
    return _memory->_tracked ? MTLHazardTrackingModeTracked : MTLHazardTrackingModeUntracked;
}
- (NSUInteger)allocatedSize { return _memory->_allocation.bytes; }
- (IOSurfaceRef)iosurface { return _memory->_surface; }

- (id<MTLHeap>)heap { return _heap; }
- (NSUInteger)heapOffset { return _heapOffset; }
- (void)makeAliasable {
    _aliasable = _heap != nil;
    [(AdrenoHeap *)_heap vacate:self];
}
- (BOOL)isAliasable { return _aliasable; }
- (BOOL)doesAliasResource:(id<MTLResource>)resource {
    AdrenoResource *other = (AdrenoResource *)resource;
    return _heap && other->_heap == _heap && _heapOffset < other->_heapOffset + other->_heapBytes &&
           other->_heapOffset < _heapOffset + _heapBytes;
}
- (BOOL)doesAliasAllResources:(const id<MTLResource> __unsafe_unretained [])others count:(NSUInteger)count {
    for (NSUInteger i = 0; i < count; i++)
        if (![self doesAliasResource:others[i]]) return NO;
    return YES;
}
- (BOOL)doesAliasAnyResources:(const id<MTLResource> __unsafe_unretained [])others count:(NSUInteger)count {
    for (NSUInteger i = 0; i < count; i++)
        if ([self doesAliasResource:others[i]]) return YES;
    return NO;
}

- (MTLPurgeableState)setPurgeableState:(MTLPurgeableState)state {
    return _heap ? MTLPurgeableStateNonVolatile : [_memory setPurgeableState:state];
}
- (BOOL)isPurgeable { return [self setPurgeableState:MTLPurgeableStateKeepCurrent] == MTLPurgeableStateVolatile; }

// Memory is charged to the process that allocates it.
- (kern_return_t)setOwnerWithIdentity:(task_id_token_t)token { return KERN_NOT_SUPPORTED; }
- (int)responsibleProcess { return getpid(); }
- (void)setResponsibleProcess:(int)process {}
- (NSUInteger)protectionOptions { return 0; }

- (BOOL)isComplete { return ![_device isUsing:_memory]; }
- (BOOL)isWriteComplete { return self.isComplete; }
- (void)waitUntilComplete { [_device waitForUseOf:_memory]; }

@end
