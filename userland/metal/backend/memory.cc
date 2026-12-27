// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <algorithm>
#include "device.h"
#include "util/u_math.h"

namespace adreno {

// The kernel hands out 16 KiB pages, so a request of two or more wastes little by having its own.
constexpr VkDeviceSize blockBytes = 256 << 10, largestShared = 32 << 10;
constexpr VkDeviceSize cacheLine = 64;                 // of the GPU: neighbours in a block must not share one

static bool allocateWhole(Device *d, VkDeviceSize bytes, VkMemoryPropertyFlags wanted, Allocation *out) {
    const auto &types = state(d).tu->physical_device->memory;
    const uint32_t type = std::find(types.types, types.types + types.type_count, wanted) - types.types;
    if (type == types.type_count)
        return false;
    const VkMemoryAllocateInfo info = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = bytes, .memoryTypeIndex = type};
    VkDeviceMemory handle;
    if (vkAllocateMemory(d->handle, &info, nullptr, &handle) != VK_SUCCESS)
        return false;
    const tu_device_memory *memory = tu_device_memory_from_handle(handle);
    *out = {.memory = handle, .bytes = bytes, .address = memory->iova, .contents = memory->bo ? memory->bo->map : nullptr};
    return true;
}

static VkMemoryPropertyFlags properties(Storage storage) {
    constexpr VkMemoryPropertyFlags device = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    constexpr VkMemoryPropertyFlags shared = device | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    switch (storage) {
    case Storage::Private: return device;
    case Storage::Shared: return shared;
    case Storage::Cached: return shared | VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    case Storage::Memoryless: return device | VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT;
    }
    UNREACHABLE("a storage");
}

static void reuse(Device *d, Pool &pool) {
    while (!pool.freed.empty() && state(d).jobs.done(pool.freed.front().job)) {
        const Pool::Range range = pool.freed.front();
        pool.freed.pop_front();
        util_vma_heap_free(&range.block->ranges, range.address, range.bytes);
        if (range.block->ranges.free_size == blockBytes && pool.blocks.size() > 1) {
            std::erase(pool.blocks, range.block);
            util_vma_heap_finish(&range.block->ranges);
            free(d, range.block->whole);
            delete range.block;
        }
    }
}

static bool allocateRange(Device *d, VkDeviceSize bytes, VkDeviceSize alignment, Storage storage, Allocation *out) {
    Pool &pool = storage == Storage::Cached ? state(d).cached : state(d).writeCombined;
    std::unique_lock lock(pool.mutex);
    reuse(d, pool);

    const VkDeviceSize taken = align64(bytes, cacheLine);
    uint64_t address = 0;
    Block *block = nullptr;
    for (size_t i = 0; i < pool.blocks.size() && !address; i++) {
        block = pool.blocks[i];
        address = util_vma_heap_alloc(&block->ranges, taken, std::max(alignment, cacheLine));
    }
    if (!address) {
        Allocation whole;
        if (!allocateWhole(d, blockBytes, properties(storage == Storage::Cached ? storage : Storage::Shared), &whole))
            return false;
        block = new Block{.whole = whole, .cached = storage == Storage::Cached};
        util_vma_heap_init(&block->ranges, whole.address, blockBytes);
        pool.blocks.push_back(block);
        address = util_vma_heap_alloc(&block->ranges, taken, std::max(alignment, cacheLine));
    }
    lock.unlock();

    const VkDeviceSize offset = address - block->whole.address;
    char *contents = static_cast<char *>(block->whole.contents) + offset;
    memset(contents, 0, taken);
    *out = {.memory = block->whole.memory, .offset = offset, .bytes = bytes, .address = address,
            .contents = storage == Storage::Private ? nullptr : contents, .block = block};
    return true;
}

bool allocate(Device *d, VkDeviceSize bytes, VkDeviceSize alignment, Storage storage, Allocation *out) {
    if (bytes > largestShared || storage == Storage::Memoryless)
        return allocateWhole(d, bytes, properties(storage), out);
    return allocateRange(d, bytes, alignment, storage, out);
}

static kern_return_t import(Device *d, GpuBoSource source, uint64_t object, VkDeviceSize bytes, void *contents, Allocation *out) {
    tu_device *tu = state(d).tu;
    struct tu_bo *bo;
    if (kern_return_t failed = tu_darwin_import(tu, source, object, bytes, &bo))
        return failed;
    const VkMemoryAllocateInfo info = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = bo->size};
    auto *memory = static_cast<tu_device_memory *>(vk_device_memory_create(&tu->vk, &info, nullptr, sizeof(tu_device_memory)));
    if (!memory) {
        tu_bo_finish(tu, bo);
        return kIOReturnNoMemory;
    }
    memory->bo = bo;
    memory->iova = bo->iova;
    memory->size = bo->size;
    memory->refcnt = 1;
    vk_memory_budget_add(tu->physical_device->memory_budget, 0, bo->size);    // vkFreeMemory takes it off
    *out = {.memory = tu_device_memory_to_handle(memory), .bytes = bo->size, .address = bo->iova, .contents = contents};
    return KERN_SUCCESS;
}

kern_return_t importSurface(Device *d, uint32_t surfaceID, Allocation *out) { return import(d, GpuBoSurface, surfaceID, 0, nullptr, out); }

kern_return_t importPages(Device *d, void *pages, VkDeviceSize bytes, Allocation *out) {
    return import(d, GpuBoPages, reinterpret_cast<uintptr_t>(pages), bytes, pages, out);
}

void free(Device *d, const Allocation &allocation) {
    if (!allocation.block) {
        vkFreeMemory(d->handle, allocation.memory, nullptr);
        return;
    }
    Pool &pool = allocation.block->cached ? state(d).cached : state(d).writeCombined;
    std::lock_guard lock(pool.mutex);
    pool.freed.push_back({state(d).jobs.newest(), allocation.block, allocation.address, align64(allocation.bytes, cacheLine)});
}

Purgeable setPurgeable(Device *, const Allocation &allocation, Purgeable wanted) {
    static_assert(int(Purgeable::Keep) == GpuBoKeep && int(Purgeable::Volatile) == GpuBoVolatile && int(Purgeable::Empty) == GpuBoEmpty);
    if (allocation.block)
        return Purgeable::Keep;
    const tu_device_memory *memory = tu_device_memory_from_handle(allocation.memory);
    const tu_bo *bo = memory->lazy ? memory->lazy_vma.kgsl.virtual_bo : memory->bo;
    GpuBoState state = {.handle = tu_darwin_handle(bo), .state = uint32_t(wanted)};
    return kernel::call(GpuMethodBoState, state, &state) == KERN_SUCCESS ? Purgeable(state.state) : Purgeable::Empty;
}

}  // namespace adreno
