// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "device.h"

namespace adreno {

bool Jobs::done(uint64_t job) {
    std::lock_guard lock(mutex);
    while (!unfinished.empty() && (completed(unfinished.front().queue) >= unfinished.front().value || kernel::lost())) {
        Queue *queue = unfinished.front().queue;
        unfinished.pop_front();
        if (!--queue->unfinished && queue->closed)
            drop(queue);
    }
    return job + unfinished.size() <= newest();
}

void Jobs::add(Queue *queue, uint64_t value) {
    std::lock_guard lock(mutex);
    unfinished.push_back({queue, value});
    queue->unfinished++;
    added.fetch_add(1, std::memory_order_release);
}

Queue *Jobs::open(tu_device *device) {
    auto *queue = new Queue{};
    if (kernel::call(GpuMethodQueueCreate, nullptr, 0, &queue->kernel, sizeof(queue->kernel)) != KERN_SUCCESS) {
        delete queue;
        return nullptr;
    }
    const VkDeviceQueueCreateInfo info = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1};
    std::lock_guard lock(mutex);
    if (tu_queue_init(device, &queue->tu, TU_QUEUE_GFX, VK_QUEUE_GLOBAL_PRIORITY_MEDIUM, 0, &info, nullptr) != VK_SUCCESS) {
        kernel::call(GpuMethodClose, GpuHandle{queue->kernel.handle});
        delete queue;
        return nullptr;
    }
    return queue;
}

void Jobs::close(Queue *queue) {
    std::lock_guard lock(mutex);
    queue->closed = true;
    if (!queue->unfinished)
        drop(queue);
}

void Jobs::drop(Queue *queue) {
    tu_queue_finish(&queue->tu);
    kernel::call(GpuMethodClose, GpuHandle{queue->kernel.handle});
    delete queue;
}

}  // namespace adreno
