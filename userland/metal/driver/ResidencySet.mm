// SPDX-License-Identifier: BSD-2-Clause-Patent
#import "ResidencySet.h"

@implementation AdrenoResidencySet {
    AdrenoDevice *__unsafe_unretained _device;
    NSMutableSet<id<MTLAllocation>> *_wanted;
    NSSet<id<MTLAllocation>> *_committed;
    NSArray<AdrenoMemory *> *_surfaces;                // of the committed ones, as each submission asks for them
}

- (instancetype)initWithDevice:(AdrenoDevice *)device descriptor:(MTLResidencySetDescriptor *)descriptor {
    if (!(self = [super init])) return nil;
    _device = device;
    _wanted = [NSMutableSet setWithCapacity:descriptor.initialCapacity];
    _committed = [NSSet set];
    self.label = descriptor.label;
    return self;
}

- (id<MTLDevice>)device { return _device; }

- (void)addAllocation:(id<MTLAllocation>)allocation {
    @synchronized(self) { [_wanted addObject:allocation]; }
}
- (void)addAllocations:(const id<MTLAllocation> __unsafe_unretained [])allocations count:(NSUInteger)count {
    @synchronized(self) {
        for (NSUInteger i = 0; i < count; i++) [_wanted addObject:allocations[i]];
    }
}
- (void)removeAllocation:(id<MTLAllocation>)allocation {
    @synchronized(self) { [_wanted removeObject:allocation]; }
}
- (void)removeAllocations:(const id<MTLAllocation> __unsafe_unretained [])allocations count:(NSUInteger)count {
    @synchronized(self) {
        for (NSUInteger i = 0; i < count; i++) [_wanted removeObject:allocations[i]];
    }
}
- (void)removeAllAllocations {
    @synchronized(self) { [_wanted removeAllObjects]; }
}
- (void)commit {
    @synchronized(self) {
        _committed = [_wanted copy];
        NSMutableArray<AdrenoMemory *> *surfaces = [NSMutableArray array];
        for (id allocation in _committed)
            if ([allocation isKindOfClass:AdrenoResource.class] && ((AdrenoResource *)allocation).iosurface)
                [surfaces addObject:[_device memoryOfSurface:((AdrenoResource *)allocation).iosurface]];
        _surfaces = surfaces;
    }
}
- (BOOL)containsAllocation:(id<MTLAllocation>)allocation {
    @synchronized(self) { return [_wanted containsObject:allocation]; }
}
- (NSArray<id<MTLAllocation>> *)allAllocations {
    @synchronized(self) { return _wanted.allObjects; }
}
- (NSArray<id<MTLAllocation>> *)allCommittedAllocations {
    @synchronized(self) { return _committed.allObjects; }
}
- (NSUInteger)allocationCount {
    @synchronized(self) { return _wanted.count; }
}
- (uint64_t)allocatedSize {
    @synchronized(self) {
        uint64_t bytes = 0;
        for (id<MTLAllocation> allocation in _committed) bytes += allocation.allocatedSize;
        return bytes;
    }
}

- (void)requestResidency {}
- (void)endResidency {}

- (void)forEachSurface:(NS_NOESCAPE void (^)(AdrenoMemory *memory))visit {
    @synchronized(self) {
        for (AdrenoMemory *surface in _surfaces) visit(surface);
    }
}

@end
