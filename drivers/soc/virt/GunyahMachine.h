// SPDX-License-Identifier: BSD-2-Clause-Patent
// One virtual machine: its memory, vCPUs and doorbells, and its life cycle after vm_mgr.c of linux-sm8750 e870203,
// drivers/virt/gunyah.
#pragma once
#include <IOKit/IOMemoryDescriptor.h>

#include "GunyahRm.h"

namespace gunyah {

struct Vcpu {
  uint64_t cap;
  Line *line;
};
struct Bell {
  uint64_t cap;
  uint32_t label;
};

// Memory for one RM parcel: contiguous runs, which the RM maps one after the other in the guest. Their pages belong to a memory entry
// and live as long as it or a mapping of it does.
struct Memory {
  uint64_t bytes;
  ipc_port_t entry;
  MemEntry *runs;
  uint32_t count, room;
  IOMemoryDescriptor *pages;   // the runs, to write and flush them by physical address
  uint32_t handle;
  bool handed;   // the RM has it, or may have it

  IOReturn allocate(uint64_t size);
  IOReturn map(task_t task, uint64_t address) const;
  IOReturn write(IOMemoryDescriptor *from) const;
  IOReturn flush() const;
  void free();
};

struct Machine {
  static constexpr unsigned kVcpus = 8, kBells = 32;   // as many vCPUs as the SM8750 has CPUs; a bell for each device
  Machine *next;
  volatile uint8_t status;
  uint16_t vmid, exitType;
  Memory ram;     // shared with the guest: the client maps it and serves the guest's devices from it
  Memory image;   // lent to it: what it starts from, with the device tree for the RM, which takes no shared memory for that
  Vcpu vcpus[kVcpus];
  Bell bells[kBells];
  unsigned vcpuCount, bellCount;

  IOReturn give(Memory &memory, bool share);
  IOReturn boot(uint64_t dtbOffset, uint64_t dtbBytes);
  IOReturn resources();
  void setStatus(uint8_t value);
  uint8_t waitWhile(uint8_t value);
  bool takeDown();
};

}  // namespace gunyah
