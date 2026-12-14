// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "Sm8750PowerContract.h"
#include "DpuPanel.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <map>

using namespace sm8750dpu;

static unsigned gTestFailures;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++gTestFailures; } } while (0)

int main()
{
  // 1. Sm8750PowerContract::displayScanout before and after Sm8750Dpu publication.
  CHECK(sm8750power::displayScanout(nullptr) == sm8750power::Scanout::unknown);

  IOService dpu;
  CHECK(sm8750power::displayScanout(&dpu) == sm8750power::Scanout::unknown);

  auto setBool = [&](const char *key, bool val) {
    dpu.setProperty(key, val ? kOSBooleanTrue : kOSBooleanFalse);
  };
  auto setStr = [&](const char *key, const char *val) {
    auto *s = OSString::withCString(val);
    dpu.setProperty(key, s);
    s->release();
  };

  // Case A: panel slice disabled (sm8750-dpu-panel=0), awake scanout -> published true -> running (not unknown).
  setBool("sm8750-display-scanout", panel::scanoutActive(false, false, false));
  CHECK(sm8750power::displayScanout(&dpu) == sm8750power::Scanout::running);

  // Case B: panel awake with panel slice enabled.
  setStr("sm8750-dpu-panel", "awake");
  setBool("sm8750-display-scanout", panel::scanoutActive(false, false, false));
  CHECK(sm8750power::displayScanout(&dpu) == sm8750power::Scanout::running);

  // Case C: display off -> panel asleep and timing engines stopped -> GPU must read Scanout::stopped.
  setStr("sm8750-dpu-panel", "asleep");
  setBool("sm8750-display-scanout", panel::scanoutActive(true, true, false));
  CHECK(sm8750power::displayScanout(&dpu) == sm8750power::Scanout::stopped);

  // Case D: panel in DCS sleep while timing engines remain running (sm8750-dpu-panel-engines=0) -> running.
  setBool("sm8750-display-scanout", panel::scanoutActive(true, false, false));
  CHECK(sm8750power::displayScanout(&dpu) == sm8750power::Scanout::running);

  // Case E: panel wake/sleep fault (unsafe) -> treated as running.
  setStr("sm8750-dpu-panel", "fault");
  setBool("sm8750-display-scanout", panel::scanoutActive(true, true, true));
  CHECK(sm8750power::displayScanout(&dpu) == sm8750power::Scanout::running);

  // Case F: s2idle scanout stop with panel slice disabled -> Scanout::stopped.
  setBool("sm8750-display-scanout", panel::scanoutActive(false, false, false, true, false));
  CHECK(sm8750power::displayScanout(&dpu) == sm8750power::Scanout::stopped);

  // Case G: external display active overrides internal panel/s2idle stop -> Scanout::running.
  setBool("sm8750-display-scanout", panel::scanoutActive(true, true, false, true, true));
  CHECK(sm8750power::displayScanout(&dpu) == sm8750power::Scanout::running);

  // 2. Gated MMIO reads in panel::readSleepStatus and bounded log formatting.
  struct Hw {
    std::map<uint64_t, uint32_t> regs;
    unsigned gccReads = 0, dispccReads = 0, intfReads = 0;
    uint32_t operator()(uint64_t pa)
    {
      if ((pa & ~0xfffffull) == kGcc) ++gccReads;
      else if ((pa & ~0xfffffull) == kDispCc) ++dispccReads;
      else ++intfReads;
      auto it = regs.find(pa);
      return it == regs.end() ? 0u : it->second;
    }
  };

  char line[256];
  // 2a. GCC AHB gated -> must not read DISPCC or INTF.
  {
    Hw hw;
    hw.regs[kGcc + kGccDispAhb] = 0x80000000u;
    const auto st = panel::readSleepStatus(std::ref(hw));
    CHECK(!st.gccOk && !st.dispccRead && !st.intfRead);
    CHECK(hw.gccReads == 1 && hw.dispccReads == 0 && hw.intfReads == 0);
    panel::formatSleepStatus(line, 245, 1, "unmanaged", "unmanaged", "running", st);
    CHECK(std::strlen(line) <= 244);
    CHECK(std::strstr(line, "mdss-gdsc=unreadable(gcc=0x80000000)") != nullptr);
    CHECK(std::strstr(line, "intf1=not-read intf2=not-read") != nullptr);
  }

  // 2b. GCC AHB HW-gated (CLK_ENABLE | HW_CTL), MDSS GDSC off -> must not read INTF.
  {
    Hw hw;
    hw.regs[kGcc + kGccDispAhb] = 0x88000003u;
    hw.regs[kDispCc + kCcMdssGdsc] = 0x00000000u;
    hw.regs[kDispCc + kCcAhb] = 0x00000003u;
    hw.regs[kDispCc + kCcMdp] = 0x00000003u;
    const auto st = panel::readSleepStatus(std::ref(hw));
    CHECK(st.gccOk && st.dispccRead && !st.gdscPowered && !st.intfRead);
    CHECK(hw.gccReads == 1 && hw.dispccReads == 3 && hw.intfReads == 0);
    panel::formatSleepStatus(line, 245, 2, "off", "asleep", "stopped", st);
    CHECK(std::strlen(line) <= 244);
    CHECK(std::strstr(line, "mdss-gdsc=off(") != nullptr);
    CHECK(std::strstr(line, "intf1=not-read intf2=not-read") != nullptr);
  }

  // 2c. MDSS GDSC on, MDP clock off -> must not read INTF.
  {
    Hw hw;
    hw.regs[kGcc + kGccDispAhb] = 0x00000000u;
    hw.regs[kDispCc + kCcMdssGdsc] = 0x80000000u;
    hw.regs[kDispCc + kCcAhb] = 0x00000000u;
    hw.regs[kDispCc + kCcMdp] = 0x80000001u;
    const auto st = panel::readSleepStatus(std::ref(hw));
    CHECK(st.gccOk && st.dispccRead && st.gdscPowered && !st.intfRead);
    CHECK(hw.intfReads == 0);
  }

  // 2d. All powered and clocked, INTF1/INTF2 running vs stopped.
  {
    Hw hw;
    hw.regs[kGcc + kGccDispAhb] = 0x88000003u;
    hw.regs[kDispCc + kCcMdssGdsc] = 0x80000000u;
    hw.regs[kDispCc + kCcAhb] = 0x00000000u;
    hw.regs[kDispCc + kCcMdp] = 0x00000000u;
    hw.regs[panel::intfReg(1, kIntfEn)] = 0x1u;
    hw.regs[panel::intfReg(1, kIntfStatus)] = 0x12345678u;
    hw.regs[panel::intfReg(2, kIntfEn)] = 0x1u;
    hw.regs[panel::intfReg(2, kIntfStatus)] = 0x9abcdef0u;
    const auto st = panel::readSleepStatus(std::ref(hw));
    CHECK(st.gccOk && st.dispccRead && st.gdscPowered && st.intfRead);
    CHECK(hw.intfReads == 4);
    panel::formatSleepStatus(line, 245, 3, "unmanaged", "unmanaged", "running", st);
    CHECK(std::strlen(line) <= 244);
    CHECK(std::strstr(line, "mdss-gdsc=on(0x80000000)") != nullptr);
    CHECK(std::strstr(line, "intf1=on(0x1,0x12345678)") != nullptr);
    CHECK(std::strstr(line, "intf2=on(0x1,0x9abcdef0)") != nullptr);

    hw.regs[panel::intfReg(1, kIntfEn)] = 0x0u;
    hw.regs[panel::intfReg(2, kIntfEn)] = 0x0u;
    const auto stOff = panel::readSleepStatus(std::ref(hw));
    panel::formatSleepStatus(line, 245, 4, "off", "asleep", "stopped", stOff);
    CHECK(std::strlen(line) <= 244);
    CHECK(std::strstr(line, "intf1=off(") != nullptr);
    CHECK(std::strstr(line, "intf2=off(") != nullptr);
  }

  if (gTestFailures) return 1;
  std::puts("display-scanout host tests: OK");
  return 0;
}
