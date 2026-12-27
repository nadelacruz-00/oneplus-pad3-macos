// SPDX-License-Identifier: BSD-2-Clause-Patent
// The process's connection to the GPU driver, over gpu_abi.h.
#pragma once
#include <IOKit/IOKitLib.h>
#include "gpu_abi.h"

namespace kernel {

bool connect(io_service_t accelerator);
const GpuInfo &info();
const GpuPage *page();

kern_return_t call(GpuMethod, const void *in, size_t inBytes, void *out, size_t outBytes);

template <class In>
kern_return_t call(GpuMethod method, const In &in) { return call(method, &in, sizeof(in), nullptr, 0); }
template <class In, class Out>
kern_return_t call(GpuMethod method, const In &in, Out *out) { return call(method, &in, sizeof(in), out, sizeof(*out)); }

inline uint64_t slot(uint32_t index) { return __atomic_load_n(&page()->slots[index], __ATOMIC_ACQUIRE); }
inline bool lost() { return __atomic_load_n(&page()->lost, __ATOMIC_ACQUIRE); }

}  // namespace kernel
