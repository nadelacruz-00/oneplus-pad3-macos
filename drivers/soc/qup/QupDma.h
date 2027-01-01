// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>
#include "QupStream.h"
class IOBufferMemoryDescriptor;
class IOService;
namespace qupdma {
// One IOVA page in a wrapper's own stage-1 domain. RX and TX have disjoint cache lines.
constexpr unsigned rxBus=0x40000000, rxSize=2048, txBus=rxBus+rxSize, txSize=2048;
struct Stream {unsigned smmu,smmuSize,sid;};
struct Domain {
    // Again after a system sleep, which may have reset the bank: the DMA must be idle.
    bool prepare(IOService *owner,const Stream &stream);
    void armRx();
    void fetchRx(uint8_t *out,unsigned at,unsigned n);
    uint8_t *tx() {return payload+rxSize;}
    void sendTx(unsigned n);
    void publishFault(IOService *owner);
private:
    IOBufferMemoryDescriptor *memory=nullptr;
    uint8_t *payload=nullptr;
    uint64_t root=0;
    Owner claim{};
    bool installed=false;
    void dropMemory();
};
}
