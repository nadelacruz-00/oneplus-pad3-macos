// SPDX-License-Identifier: BSD-2-Clause-Patent
// GENI SE-DMA programming, Linux qcom_geni_serial.c and qcom-geni-se.c
// at 658c139dd9f3f51acd019545febb65f7a7956be2.
#pragma once
#include <stdint.h>
namespace geni {
constexpr unsigned kDmaTxPtr=0xc30,kDmaTxIrqSet=0xc4c,kDmaTxLenIn=0xc54,kDmaTxReset=0xc58;
constexpr unsigned kDmaRxPtr=0xd30,kDmaRxIrqSet=0xd4c,kDmaRxReset=0xd58,kDmaDebug=0xe40;
constexpr unsigned kDmaDone=1,kDmaEot=2,kDmaBusError=4,kDmaResetDone=8;
constexpr unsigned kDmaParity=1u<<5,kDmaBreak=3u<<7,kRfrOpen=1u<<7;
constexpr unsigned kDmaTxActive=1,kDmaRxActive=2,kIrqRx=9,kIrqAll=15;
template<class Registers>
void submitDma(Registers &regs,bool tx,unsigned iova,unsigned bytes) {
    unsigned base=tx?kDmaTxPtr:kDmaRxPtr;
    regs.set(tx?kDmaTxIrqSet:kDmaRxIrqSet,kDmaDone|kDmaEot|kDmaBusError);
    regs.set(base,iova);
    regs.set(base+4,0);
    regs.set(base+8,tx?1u:0u);
    regs.set(base+12,bytes);
}
}
