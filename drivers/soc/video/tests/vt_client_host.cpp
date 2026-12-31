// SPDX-License-Identifier: BSD-2-Clause-Patent
// Copyright (c) 2026 OnePlus Pad 2 Pro macOS Port Contributors.
// The user client VideoToolbox opens (vt/Sm8750VideoVTParavirt.cpp): each message reaches the host with its own client's surfaces, and
// a queue that could not be mapped leaves nothing behind.
#include <atomic>
#include <cassert>
#include <cstdio>
#include "EncHostFixture.h"
#include "Sm8750VideoVTWire.h"

OSObject *hostMake_AppleVideoToolboxParavirtualizationUserClient();

namespace {
constexpr unsigned kSurfaces = 5;   // the most a message carries
std::atomic<unsigned> gMessages{0};
}

extern "C" {
void *droidvm_vthost_client_open(void *, bool (*)(void *, const uint8_t *, uint32_t), task_t task, int) { return task; }
bool droidvm_vthost_available(void) { return true; }
void droidvm_vthost_client_close(void *) {}
int droidvm_vthost_message(void *host, const uint8_t *, uint32_t, const uint32_t *surfaces, unsigned count)
{
  // The task is its client's first surface; the others follow it.
  const uint32_t first = uint32_t(reinterpret_cast<uintptr_t>(host));
  assert(count == kSurfaces);
  for (unsigned i = 0; i < count; ++i) assert(surfaces[i] == first + i);
  ++gMessages;
  return 0;
}
}

namespace {
IOUserClient *open(uintptr_t task)
{
  IOUserClient *c = static_cast<IOUserClient *>(hostMake_AppleVideoToolboxParavirtualizationUserClient());
  assert(c->initWithTask(reinterpret_cast<task_t>(task), nullptr, 0, nullptr) && c->start(nullptr));
  return c;
}
void close(IOUserClient *c)
{
  assert(c->clientClose() == kIOReturnSuccess);
  c->free();
  c->release();
}
IOReturn buffers(IOUserClient *c, uint64_t out[3])
{
  const uint64_t size = 1;
  IOExternalMethodArguments a;
  a.scalarInput = &size;
  a.scalarInputCount = 1;
  a.scalarOutput = out;
  a.scalarOutputCount = 3;
  return c->externalMethod(0, &a, nullptr, nullptr, nullptr);
}

void twoClientsSendAtOnce()
{
  constexpr unsigned kEach = 20000;
  auto run = [](uintptr_t task) {
    IOUserClient *c = open(task);
    uint64_t out[3] = {};
    assert(buffers(c, out) == kIOReturnSuccess);
    const uint8_t uuid[16] = {};
    vtwire::Writer w(reinterpret_cast<uint8_t *>(uintptr_t(out[1])), uint32_t(out[0]));
    w.header(vtwire::cc("decs"), vtwire::FlagRequest, uuid, 1);
    uint64_t in[1 + kSurfaces] = {w.size()}, status = ~0ull;
    for (unsigned i = 0; i < kSurfaces; ++i) in[1 + i] = task + i;
    IOExternalMethodArguments a;
    a.scalarInput = in;
    a.scalarInputCount = 1 + kSurfaces;
    a.scalarOutput = &status;
    for (unsigned i = 0; i < kEach; ++i) {
      a.scalarOutputCount = 1;
      assert(c->externalMethod(3, &a, nullptr, nullptr, nullptr) == kIOReturnSuccess && !status);
    }
    close(c);
  };
  std::thread one(run, 0x100), two(run, 0x200);
  one.join();
  two.join();
  assert(gMessages == 2 * kEach);
}

void queueMappingFails()
{
  IOUserClient *c = open(0x100);
  uint64_t out[3] = {};
  gRefuseNextMapping = true;
  assert(buffers(c, out) == kIOReturnNoMemory);
  assert(buffers(c, out) == kIOReturnSuccess && out[1] && out[2]);
  close(c);
  c = open(0x100);
  gRefuseNextMapping = true;
  assert(c->registerNotificationPort(1, 0, 0) == kIOReturnNoMemory);
  assert(c->registerNotificationPort(1, 0, 0) == kIOReturnSuccess);
  close(c);
}
}

int main()
{
  queueMappingFails();
  twoClientsSendAtOnce();
  std::printf("vt_client_host: PASS\n");
}
