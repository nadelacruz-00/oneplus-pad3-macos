// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <cassert>
#include <cerrno>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <string>

struct Request {
    bool p;
    size_t capacity;
    std::string *oldptr;
    size_t reported = 0;
};

static int copyout(Request *req, const void *data, size_t length)
{
    if (req->oldptr) {
        if (length > req->capacity - req->reported) return ENOMEM;
        req->oldptr->append(static_cast<const char *>(data), length);
    }
    req->reported += length;
    return 0;
}

static int proc_suser(bool root) { return root ? 0 : EPERM; }

static int scnprintf(char *buffer, size_t capacity, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    int length = std::vsnprintf(buffer, capacity, format, args);
    va_end(args);
    assert(length >= 0 && static_cast<size_t>(length) < capacity);
    return length;
}

#define SYSCTL_HANDLER_ARGS (Request *req)
#define SYSCTL_OUT(req, data, size) copyout(req, data, size)
#define ARMCPU_SPI_SLOTS 128
#define ARMCPU_SMP_SLOTS 8
static struct { uint32_t id; } gSpi[ARMCPU_SPI_SLOTS];
static uint32_t gSpiUsed;
static uint64_t armcpu_spi_cpu_counts[ARMCPU_SPI_SLOTS][ARMCPU_SMP_SLOTS];

#include "armcpu-spi-counts.inc"

int main()
{
    Request size{false, 0, nullptr};
    assert(armcpu_spi_counts_sysctl(&size) == EPERM && size.reported == 0);
    size.p = true;
    assert(armcpu_spi_counts_sysctl(&size) == 0);
    std::string actual;
    Request read{true, size.reported, &actual};
    const std::string header = "INTID CPU0 CPU1 CPU2 CPU3 CPU4 CPU5 CPU6 CPU7\n";
    assert(armcpu_spi_counts_sysctl(&read) == 0 && actual == header + '\0');

    // All slots can attach and every counter can grow after the first size probe.
    gSpiUsed = ARMCPU_SPI_SLOTS;
    std::string expected = header;
    for (unsigned slot = 0; slot < gSpiUsed; ++slot) {
        gSpi[slot].id = 1019 - slot;
        expected += std::to_string(gSpi[slot].id);
        for (unsigned cpu = 0; cpu < ARMCPU_SMP_SLOTS; ++cpu) {
            uint64_t count = slot ? UINT64_MAX - slot - cpu : (cpu == 7 ? UINT64_MAX : 0);
            armcpu_spi_cpu_counts[slot][cpu] = count;
            expected += " " + std::to_string(count);
        }
        expected += '\n';
    }
    expected += '\0';
    read.reported = 0;
    actual.clear();
    assert(armcpu_spi_counts_sysctl(&read) == 0 && actual == expected);
    read = {true, expected.size() - 1, &actual};
    actual.clear();
    assert(armcpu_spi_counts_sysctl(&read) == ENOMEM);
}
