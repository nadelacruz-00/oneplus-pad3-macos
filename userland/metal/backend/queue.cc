// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <algorithm>
#include "device.h"
#include "tu_cmd_buffer.h"

namespace adreno {

struct Event {
    uint64_t handle;
    uint32_t slot;
};

Queue *makeQueue(Device *d) { return state(d).jobs.open(state(d).tu); }
void freeQueue(Device *d, Queue *queue) { state(d).jobs.close(queue); }

static Event *event(const GpuEventCreate &request) {
    GpuEventCreated made;
    if (kernel::call(GpuMethodEventCreate, request, &made) != KERN_SUCCESS)
        return nullptr;
    return new Event{made.handle, made.value_slot};
}

Event *makeEvent(Device *, uint64_t value) { return event({.initial = value}); }
Event *openEvent(Device *, mach_port_t port) { return event({.port = port}); }

mach_port_t exportEvent(Device *, Event *event) {
    GpuPort port;
    return kernel::call(GpuMethodEventExport, GpuHandle{event->handle}, &port) == KERN_SUCCESS ? port.name : MACH_PORT_NULL;
}

uint64_t value(const Event *event) { return kernel::slot(event->slot); }
void signal(Device *, Event *event, uint64_t value) { kernel::call(GpuMethodEventSignal, GpuPoint{event->handle, value}); }

void freeEvent(Device *, Event *event) {
    kernel::call(GpuMethodClose, GpuHandle{event->handle});
    delete event;
}

// The heap may have moved since the commands, or some of the commands they execute, were recorded.
static void moveToHeap(tu_cmd_buffer *cmd, uint64_t address) {
    util_dynarray_foreach (&cmd->set0_base_points, uint32_t *, base) {
        (*base)[0] = uint32_t(address) | BINDLESS_DESCRIPTOR_64B;
        (*base)[1] = address >> 32;
    }
}

static std::vector<GpuPoint> points(std::span<const EventPoint> events) {
    std::vector<GpuPoint> result;
    for (const EventPoint &point : events)
        result.push_back({point.event->handle, point.value});
    return result;
}

uint64_t submit(Device *d, Queue *queue, std::span<const VkCommandBuffer> commands, std::span<const SurfaceUse> surfaces,
                std::span<const EventPoint> waits, std::span<const EventPoint> signals) {
    std::vector<GpuSurfaceUse> uses;
    for (const SurfaceUse &use : surfaces)
        uses.push_back({.bo = tu_darwin_handle(tu_device_memory_from_handle(use.surface)->bo),
                        .access = uint32_t(use.written ? GpuSurfaceRead | GpuSurfaceWrite : GpuSurfaceRead)});
    const std::vector<GpuPoint> waited = points(waits), signalled = points(signals);
    std::vector<vk_command_buffer *> buffers;
    for (VkCommandBuffer handle : commands)
        buffers.push_back(vk_command_buffer_from_handle(handle));
    vk_queue_submit job = {.command_buffer_count = uint32_t(buffers.size()), .command_buffers = buffers.data()};

    std::lock_guard lock(state(d).submitting);
    for (VkCommandBuffer handle : commands)
        moveToHeap(tu_cmd_buffer_from_handle(handle), heapAddress(d));
    queue->surfaces = uses;
    queue->waits = waited;
    queue->signals = signalled;
    queue->value = 0;
    const bool accepted = queue->tu.vk.driver_submit(&queue->tu.vk, &job) == VK_SUCCESS;
    if (queue->value)                                  // the first jobs of a refused submission may be running
        state(d).jobs.add(queue, queue->value);
    return accepted ? queue->value : 0;
}

uint64_t completed(const Queue *queue) { return kernel::slot(queue->kernel.value_slot); }
uint64_t newestFault(const Queue *queue) { return kernel::slot(queue->kernel.fault_slot); }

static bool wait(GpuPoint point, uint32_t slot, uint64_t deadline) {
    // An interrupt and a thread's wake-up take about 20 us, 480 ticks, so spinning for as long never more than doubles the wait.
    const uint64_t spin = std::min(deadline, mach_absolute_time() + 480);
    do {
        if (kernel::slot(slot) >= point.value)
            return true;
    } while (mach_absolute_time() < spin && !kernel::lost());

    struct { GpuWait wait; GpuPoint point; } request = {{.deadline = deadline, .count = 1}, point};
    // A signal to the thread ends the call early.
    while (kernel::call(GpuMethodWait, request) == kIOReturnTimeout && mach_absolute_time() < deadline) {}
    return kernel::slot(slot) >= point.value;
}

bool wait(Device *, const Queue *queue, uint64_t value, uint64_t deadline) {
    return wait({queue->kernel.handle, value}, queue->kernel.value_slot, deadline);
}

bool wait(Device *, const Event *event, uint64_t value, uint64_t deadline) { return wait({event->handle, value}, event->slot, deadline); }

bool waitAny(Device *, std::span<const EventPoint> events) {
    struct { GpuWait wait; GpuPoint points[mostWaitPoints]; } request;
    static_assert(sizeof request <= GpuMaxInput && sizeof request + sizeof(GpuPoint) > GpuMaxInput);
    assert(events.size() <= mostWaitPoints);
    request.wait = {.deadline = UINT64_MAX, .count = uint32_t(events.size()), .flags = GpuWaitAny};
    std::ranges::transform(events, request.points, [](const EventPoint &one) { return GpuPoint{one.event->handle, one.value}; });
    kern_return_t result;
    do {                                               // a signal to the thread ends the call early
        result = kernel::call(GpuMethodWait, &request, sizeof request.wait + events.size_bytes(), nullptr, 0);
    } while (result == kIOReturnTimeout);
    return result == KERN_SUCCESS;
}

}  // namespace adreno
