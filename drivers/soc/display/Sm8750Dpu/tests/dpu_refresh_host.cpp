// SPDX-License-Identifier: BSD-2-Clause-Patent
// The panel's refresh is the boot chain's: no slice changes it. Its modes differ in pixel clock (DpuColdLink.h), so a porch switch
// cannot reach them. The store guard refuses the timing words a switch would write, and the old switch arguments start no slice.
#include "DpuSliceArgs.h"
#include "DpuSlices.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <utility>

using namespace sm8750dpu;
using namespace sm8750dpu::slices;
static int failures;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)

static void testGuard()
{
  // The INTF timing words a porch switch wrote: refused on both INTFs, with or without the panel slice's CTL.
  CHECK(!storeAllowed(intfReg(1, kIntfVsyncPeriod), 0x1000) && !storeAllowed(intfReg(1, kIntfVsyncPeriod), 0x1000, 0));
  CHECK(!storeAllowed(intfReg(1, kIntfHsyncCtl), 0x1000) && !storeAllowed(intfReg(1, kIntfHsyncCtl), 0x1000, 0));
  CHECK(!storeAllowed(intfReg(1, kIntfVsyncWidth), 0x1000) && !storeAllowed(intfReg(1, kIntfVsyncWidth), 0x1000, 0));
  CHECK(!storeAllowed(intfReg(1, kIntfDispVStart), 0x1000) && !storeAllowed(intfReg(1, kIntfDispVStart), 0x1000, 0));
  CHECK(!storeAllowed(intfReg(1, kIntfDispVEnd), 0x1000) && !storeAllowed(intfReg(1, kIntfDispVEnd), 0x1000, 0));
  CHECK(!storeAllowed(intfReg(1, kIntfDispHctl), 0x1000) && !storeAllowed(intfReg(1, kIntfDispHctl), 0x1000, 0));
  CHECK(!storeAllowed(intfReg(2, kIntfVsyncPeriod), 0x1000) && !storeAllowed(intfReg(2, kIntfVsyncPeriod), 0x1000, 0));
  CHECK(!storeAllowed(intfReg(2, kIntfHsyncCtl), 0x1000) && !storeAllowed(intfReg(2, kIntfHsyncCtl), 0x1000, 0));
  CHECK(!storeAllowed(intfReg(2, kIntfVsyncWidth), 0x1000) && !storeAllowed(intfReg(2, kIntfVsyncWidth), 0x1000, 0));
  CHECK(!storeAllowed(intfReg(2, kIntfDispVStart), 0x1000) && !storeAllowed(intfReg(2, kIntfDispVStart), 0x1000, 0));
  CHECK(!storeAllowed(intfReg(2, kIntfDispVEnd), 0x1000) && !storeAllowed(intfReg(2, kIntfDispVEnd), 0x1000, 0));
  CHECK(!storeAllowed(intfReg(2, kIntfDispHctl), 0x1000) && !storeAllowed(intfReg(2, kIntfDispHctl), 0x1000, 0));
  // The DSI video timing words: TOTAL and the first two shadow words refused; ACTIVE_H/V were never writable.
  CHECK(!storeAllowed(dsiReg(0, kDsiTotal), 1) && !storeAllowed(dsiReg(0, kDsiTotal), 1, 0));
  CHECK(!storeAllowed(dsiReg(0, kDsiShadow[0]), 1) && !storeAllowed(dsiReg(0, kDsiShadow[0]), 1, 0));
  CHECK(!storeAllowed(dsiReg(0, kDsiShadow[1]), 1) && !storeAllowed(dsiReg(0, kDsiShadow[1]), 1, 0));
  CHECK(!storeAllowed(dsiReg(0, kDsiActiveH), 1) && !storeAllowed(dsiReg(0, kDsiActiveH), 1, 0));
  CHECK(!storeAllowed(dsiReg(0, kDsiActiveV), 1) && !storeAllowed(dsiReg(0, kDsiActiveV), 1, 0));
  CHECK(!storeAllowed(dsiReg(1, kDsiTotal), 1) && !storeAllowed(dsiReg(1, kDsiTotal), 1, 0));
  CHECK(!storeAllowed(dsiReg(1, kDsiShadow[0]), 1) && !storeAllowed(dsiReg(1, kDsiShadow[0]), 1, 0));
  CHECK(!storeAllowed(dsiReg(1, kDsiShadow[1]), 1) && !storeAllowed(dsiReg(1, kDsiShadow[1]), 1, 0));
  CHECK(!storeAllowed(dsiReg(1, kDsiActiveH), 1) && !storeAllowed(dsiReg(1, kDsiActiveH), 1, 0));
  CHECK(!storeAllowed(dsiReg(1, kDsiActiveV), 1) && !storeAllowed(dsiReg(1, kDsiActiveV), 1, 0));
  // What the panel and colour slices still write.
  CHECK(storeAllowed(intfReg(1, kIntfEn), 1) && storeAllowed(intfReg(1, kIntfEn), 0) && !storeAllowed(intfReg(1, kIntfEn), 2));
  CHECK(storeAllowed(intfReg(1, kIntfConfig), 0x80800000) && storeAllowed(intfReg(1, kIntfProgFetch), 1));
  CHECK(storeAllowed(intfReg(1, kIntfCountEn), kCountersOn) && !storeAllowed(intfReg(1, kIntfCountEn), 0));
  CHECK(storeAllowed(intfReg(2, kIntfEn), 1) && storeAllowed(intfReg(2, kIntfEn), 0) && !storeAllowed(intfReg(2, kIntfEn), 2));
  CHECK(storeAllowed(intfReg(2, kIntfConfig), 0x80800000) && storeAllowed(intfReg(2, kIntfProgFetch), 1));
  CHECK(storeAllowed(intfReg(2, kIntfCountEn), kCountersOn) && !storeAllowed(intfReg(2, kIntfCountEn), 0));
  CHECK(storeAllowed(dsiReg(0, kDsiCtrl), 1));
  CHECK(storeAllowed(dsiReg(0, kDsiCmdDmaCtrl), 1));
  CHECK(storeAllowed(dsiReg(0, kDsiDmaLength), 1));
  CHECK(storeAllowed(dsiReg(0, kDsiTrigDma), 1));
  CHECK(storeAllowed(dsiReg(0, kDsiIntrCtrl), 1));
  CHECK(storeAllowed(dsiReg(0, kDsiTpgCtrl), 1));
  CHECK(storeAllowed(dsiReg(0, kDsiTpgFifo), 1));
  CHECK(storeAllowed(dsiReg(0, kDsiDmaCtrl1), 1));
  CHECK(storeAllowed(dsiReg(0, kDsiShadow[2]), 1));
  CHECK(storeAllowed(dsiReg(0, kDsiSwReset), 1, 0) && !storeAllowed(dsiReg(0, kDsiSwReset), 1));   // the panel CTL's only
  CHECK(storeAllowed(dsiReg(0, kDsiClkCtrl), 1, 0) && !storeAllowed(dsiReg(0, kDsiClkCtrl), 1));
  CHECK(storeAllowed(dsiReg(1, kDsiCtrl), 1));
  CHECK(storeAllowed(dsiReg(1, kDsiCmdDmaCtrl), 1));
  CHECK(storeAllowed(dsiReg(1, kDsiDmaLength), 1));
  CHECK(storeAllowed(dsiReg(1, kDsiTrigDma), 1));
  CHECK(storeAllowed(dsiReg(1, kDsiIntrCtrl), 1));
  CHECK(storeAllowed(dsiReg(1, kDsiTpgCtrl), 1));
  CHECK(storeAllowed(dsiReg(1, kDsiTpgFifo), 1));
  CHECK(storeAllowed(dsiReg(1, kDsiDmaCtrl1), 1));
  CHECK(storeAllowed(dsiReg(1, kDsiShadow[2]), 1));
  CHECK(storeAllowed(dsiReg(1, kDsiSwReset), 1, 0) && !storeAllowed(dsiReg(1, kDsiSwReset), 1));   // the panel CTL's only
  CHECK(storeAllowed(dsiReg(1, kDsiClkCtrl), 1, 0) && !storeAllowed(dsiReg(1, kDsiClkCtrl), 1));
  CHECK(storeAllowed(ctlReg(0, kCtlFlush), 1) && storeAllowed(ctlReg(0, kCtlIntfFlush), 1));
  CHECK(storeAllowed(ctlReg(0, kCtlDspp0Flush), 1) && !storeAllowed(ctlReg(0, kCtlTop), 1));
  CHECK(storeAllowed(ctlReg(1, kCtlFlush), 1) && storeAllowed(ctlReg(1, kCtlIntfFlush), 1));
  CHECK(storeAllowed(ctlReg(1, kCtlDspp0Flush), 1) && !storeAllowed(ctlReg(1, kCtlTop), 1));
  CHECK(storeAllowed(ctlReg(2, kCtlFlush), 1) && storeAllowed(ctlReg(2, kCtlIntfFlush), 1));
  CHECK(storeAllowed(ctlReg(2, kCtlDspp0Flush), 1) && !storeAllowed(ctlReg(2, kCtlTop), 1));
  CHECK(storeAllowed(ctlReg(3, kCtlFlush), 1) && storeAllowed(ctlReg(3, kCtlIntfFlush), 1));
  CHECK(storeAllowed(ctlReg(3, kCtlDspp0Flush), 1) && !storeAllowed(ctlReg(3, kCtlTop), 1));
  CHECK(storeAllowed(ctlReg(4, kCtlFlush), 1) && storeAllowed(ctlReg(4, kCtlIntfFlush), 1));
  CHECK(storeAllowed(ctlReg(4, kCtlDspp0Flush), 1) && !storeAllowed(ctlReg(4, kCtlTop), 1));
  CHECK(storeAllowed(ctlReg(5, kCtlFlush), 1) && storeAllowed(ctlReg(5, kCtlIntfFlush), 1));
  CHECK(storeAllowed(ctlReg(5, kCtlDspp0Flush), 1) && !storeAllowed(ctlReg(5, kCtlTop), 1));
  CHECK(storeAllowed(ctlReg(0, kCtlStart), 1, 0) && !storeAllowed(ctlReg(0, kCtlStart), 1));
  CHECK(storeAllowed(pccReg(0, 0), 1) && storeAllowed(pccReg(0, 0x10), 1) && storeAllowed(pccReg(0, 0x30), 1));
  CHECK(!storeAllowed(pccReg(0, 0x4), 1) && !storeAllowed(pccReg(0, 0x34), 1));
  CHECK(storeAllowed(pccReg(1, 0), 1) && storeAllowed(pccReg(1, 0x10), 1) && storeAllowed(pccReg(1, 0x30), 1));
  CHECK(!storeAllowed(pccReg(1, 0x4), 1) && !storeAllowed(pccReg(1, 0x34), 1));
  CHECK(storeAllowed(pccReg(2, 0), 1) && storeAllowed(pccReg(2, 0x10), 1) && storeAllowed(pccReg(2, 0x30), 1));
  CHECK(!storeAllowed(pccReg(2, 0x4), 1) && !storeAllowed(pccReg(2, 0x34), 1));
  CHECK(storeAllowed(pccReg(3, 0), 1) && storeAllowed(pccReg(3, 0x10), 1) && storeAllowed(pccReg(3, 0x30), 1));
  CHECK(!storeAllowed(pccReg(3, 0x4), 1) && !storeAllowed(pccReg(3, 0x34), 1));
  CHECK(storeAllowed(kMdp + kTopIntrClear, kUnderrunBits) && !storeAllowed(kMdp + kTopIntrClear, 1u << 27));
  CHECK(!storeAllowed(intfReg(1, kIntfEn) + 2, 1));   // unaligned
}

static void testArgs()
{
  const auto args = [](std::initializer_list<std::pair<const char *, const char *>> set) {
    return readStartupArgs(
        [&](const char *name, void *out, int) {
          for (auto &kv : set)
            if (!std::strcmp(kv.first, name)) {
              *static_cast<uint32_t *>(out) = uint32_t(std::atoi(kv.second));
              return true;
            }
          return false;
        },
        [&](const char *name, char *out, int size) {
          for (auto &kv : set)
            if (!std::strcmp(kv.first, name)) {
              std::snprintf(out, size_t(size), "%s", kv.second);
              return true;
            }
          return false;
        });
  };
  CHECK(!args({{"sm8750-dpu", "2"}, {"sm8750-dpu-refresh", "auto"}, {"sm8750-dpu-modes", "144"}}).wanted());
  CHECK(args({{"sm8750-dpu", "2"}, {"sm8750-dpu-pcc", "1"}}).wanted());
  CHECK(args({{"sm8750-dpu", "2"}, {"sm8750-dpu-modes", "144"}}).ahbVote == 0);   // no slice that writes: no vote
}

int main()
{
  testGuard();
  testArgs();
  std::printf(failures ? "Sm8750Dpu refresh host tests: %d failures\n" : "Sm8750Dpu refresh host tests: all passed\n", failures);
  return failures ? 1 : 0;
}
