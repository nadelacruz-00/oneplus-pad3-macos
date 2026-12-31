// SPDX-License-Identifier: BSD-2-Clause-Patent
// A timed register model of a video panel's path for the colour's host test (dpu_pcc_host.cpp): the Io of DpuSlices.h over simulated
// time. The two timing engines count frames and lines together; CTL0's flush latches at a frame start the DSPPs' PCC words named in
// CTL_DSPP_n_FLUSH and the UCSC words of the pipes in the flush (VIG0 and VIG1 scan); a store DpuSlices.h does not allow is refused and
// recorded. A store can be dropped (dropStore), a flush bit held (flushHeld).
#pragma once
#include "DpuSlices.h"
#include <cstdint>
#include <cstdio>
#include <map>
#include <vector>

namespace model {
using namespace sm8750dpu;
using namespace sm8750dpu::slices;

constexpr uint32_t kHtotal = 576, kVtotal = 2310;
constexpr uint64_t kLineNs = 3608, kFrameNs = kVtotal * kLineNs;

struct Store {
  uint64_t ns, pa;
  uint32_t v;
};

struct Dpu {
  bool running = true;
  uint32_t flushHeld = 0;   // CTL_FLUSH bits that never clear
  uint64_t dropStore = 0;   // an accepted store whose read-back does not change
  uint32_t dropValue = 0;
  unsigned dropCount = 0;

  uint64_t ns = 0, start = 0;
  uint32_t frames = 1000, ctlFlush = 0, ctlIntfFlush = 0, dsppFlush[4] = {};
  uint32_t pccShadow[4][13] = {}, pccActive[4][13] = {};
  std::map<uint64_t, uint32_t> regs;
  std::vector<Store> stores;
  std::vector<uint64_t> refused;
  uint32_t ucscActive[kPipeCount][2][kUcscWords] = {};

  Dpu()
  {
    regs[kGcc + kGccDispAhb] = 1;
    regs[kDispCc + kCcMdssGdsc] = 0x80000000u;
    regs[kDispCc + kCcAhb] = 1;
    regs[kDispCc + kCcMdp] = 1;
    regs[ctlReg(0, kCtlTop)] = 0xf0000000u;
    regs[ctlReg(0, kCtlIntfActive)] = kIntfFlushDsi;
    regs[ctlReg(0, kCtlIntfMaster)] = kDsiIntfMaster;
    regs[ctlReg(0, kCtlLayerActive)] = 0x3;
    regs[ctlReg(0, kCtlFetchActive)] = 0x30000;
    for (unsigned i = 1; i <= 2; ++i) {
      regs[intfReg(i, kIntfEn)] = 1;
      regs[intfReg(i, kIntfHsyncCtl)] = kHtotal << 16 | 16;
      regs[intfReg(i, kIntfVsyncPeriod)] = kVtotal * kHtotal;
      regs[dsiReg(i - 1, kDsiCtrl)] = 0x1f3;
    }
  }

  void latchCtl()
  {
    if (ctlFlush & kFlushDspp)
      for (unsigned d = 0; d < 4; ++d)
        if (dsppFlush[d] & kDsppFlushPcc)
          for (unsigned k = 0; k < 13; ++k) pccActive[d][k] = pccShadow[d][k];
    for (unsigned p = 0; p < kPipeCount; ++p)
      if ((ctlFlush >> kPipes[p].flushBit) & 1u)
        for (unsigned r = 0; r < 2; ++r)
          for (unsigned k = 0; k < kUcscWords; ++k) ucscActive[p][r][k] = regs[ucscReg(p, r, k)];
    ctlFlush &= flushHeld;
    ctlIntfFlush = 0;
    for (uint32_t &f : dsppFlush) f = 0;
  }
  void tick(uint64_t dns)
  {
    ns += dns;
    if (!running) start = ns;
    for (; ns - start >= kFrameNs; start += kFrameNs, ++frames) latchCtl();
  }

  uint32_t rd(uint64_t pa)
  {
    tick(150);
    for (unsigned i = 1; i <= 2; ++i) {
      if (pa == intfReg(i, kIntfStatus)) return running;
      if (pa == intfReg(i, kIntfFrameCount)) return frames;
      if (pa == intfReg(i, kIntfLineCount)) return uint32_t((ns - start) / kLineNs);
    }
    if (pa == ctlReg(0, kCtlFlush)) return ctlFlush;
    if (pa == ctlReg(0, kCtlIntfFlush)) return ctlIntfFlush;
    for (unsigned d = 0; d < 4; ++d) {
      if (pa == ctlReg(0, kCtlDspp0Flush + 4 * d)) return dsppFlush[d];
      if (pa >= pccReg(d, 0) && pa <= pccReg(d, 0x30)) return pccShadow[d][(pa - pccReg(d, 0)) / 4];
    }
    auto it = regs.find(pa);
    return it == regs.end() ? 0 : it->second;
  }
  bool wr(uint64_t pa, uint32_t v)
  {
    tick(150);
    if (!storeAllowed(pa, v)) {
      refused.push_back(pa);
      return false;
    }
    stores.push_back({ns, pa, v});
    if (dropCount && pa == dropStore && v == dropValue) {
      --dropCount;
      return true;
    }
    if (pa == ctlReg(0, kCtlFlush)) ctlFlush |= v;
    else if (pa == ctlReg(0, kCtlIntfFlush)) ctlIntfFlush = v;
    else regs[pa] = v;
    for (unsigned d = 0; d < 4; ++d) {
      if (pa == ctlReg(0, kCtlDspp0Flush + 4 * d)) dsppFlush[d] = v;
      if (pa >= pccReg(d, 0) && pa <= pccReg(d, 0x30)) pccShadow[d][(pa - pccReg(d, 0)) / 4] = v;
    }
    return true;
  }
  void delayUs(uint32_t us) { tick(uint64_t(us) * 1000); }
  void sleepMs(uint32_t ms) { tick(uint64_t(ms) * 1000000); }
  uint64_t nowUs() { return ns / 1000; }
  uintptr_t irqOff() { return 0; }
  void irqRestore(uintptr_t) {}

  unsigned storesTo(uint64_t pa) const
  {
    unsigned n = 0;
    for (const Store &s : stores) n += s.pa == pa;
    return n;
  }
  int firstStore(uint64_t pa, uint32_t v) const
  {
    for (size_t k = 0; k < stores.size(); ++k)
      if (stores[k].pa == pa && stores[k].v == v) return int(k);
    return -1;
  }
  bool anyStoreIn(uint64_t base, uint64_t bytes) const
  {
    for (const Store &s : stores)
      if (s.pa >= base && s.pa < base + bytes) return true;
    return false;
  }
};

}  // namespace model
