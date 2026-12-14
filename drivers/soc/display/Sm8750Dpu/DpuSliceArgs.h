// SPDX-License-Identifier: BSD-2-Clause-Patent
// Boot options for the writing slices. The caller supplies the boot-argument readers.
#pragma once
#include <stdint.h>
#include <string.h>

namespace sm8750dpu::slices {

struct SliceArgs {
  unsigned level = 0;
  unsigned pcc = 0, pccEncode = 1, pccNegative = 0;
  bool nightShift = false;
  bool pccTest = false;
  int32_t pccTestMilli[3] = {1000, 1000, 1000};
  unsigned panel = 0, panelEngines = 1, panelHs = 0, panelTest = 0;
  bool panelTrace = false, panelVideoOnly = false;
  unsigned ahbVote = 0;   // sm8750-dpu-ahb-vote: 1 = the gate's Linux rule for GCC's display AHB (DpuAhbVote.h)

  bool wanted() const { return pcc || panel || nightShift; }
};

template <class ReadNumber, class ReadString>
SliceArgs readStartupArgs(ReadNumber readNumber, ReadString readString)
{
  const auto argNumber = [&](const char *name, uint32_t fallback, uint32_t lo, uint32_t hi) {
    uint32_t v = fallback;
    if (!readNumber(name, &v, sizeof v)) v = fallback;
    return v < lo ? lo : v > hi ? hi : v;
  };
  SliceArgs args;
  args.level = argNumber("sm8750-dpu", 0, 0, 100);
  char s[32] = {};
  args.pcc = argNumber("sm8750-dpu-pcc", 0, 0, 2);
  uint32_t nightShift = 0;
  readNumber("native-gop-display-night-shift", &nightShift, sizeof nightShift);
  args.nightShift = nightShift == 1;
  if (args.nightShift) args.pcc = 0;   // the two experiments share one PCC
  const unsigned panelArg = argNumber("sm8750-dpu-panel", 0, 0, UINT32_MAX);
  args.panel = panelArg != 0;
  args.panelTrace = panelArg == 1;
  args.panelVideoOnly = argNumber("sm8750-dpu-panel-video-only", 0, 0, UINT32_MAX) == 1;
  args.ahbVote = argNumber("sm8750-dpu-ahb-vote", (args.nightShift || args.panel) && args.level >= 2 ? 1 : 0, 0, 2);
  args.pccEncode = argNumber("sm8750-dpu-pcc-encode", 1, 0, 1);
  args.pccNegative = argNumber("sm8750-dpu-pcc-negative", 0, 0, 1);
  if (readString("sm8750-dpu-pcc-test", s, sizeof s)) {
    unsigned k = 0, v = 0;
    bool digit = false, ok = true;
    for (const char *c = s;; ++c) {
      if (*c >= '0' && *c <= '9') {
        v = v * 10 + unsigned(*c - '0');
        digit = true;
        if (v > 4000) {
          ok = false;
          break;
        }
      } else if (*c == ',' || !*c) {
        ok &= digit && k < 3;
        if (ok) args.pccTestMilli[k++] = int32_t(v);
        v = 0;
        digit = false;
        if (!*c) break;
      } else {
        ok = false;
        break;
      }
    }
    args.pccTest = ok && k == 3;
  }
  args.panelEngines = argNumber("sm8750-dpu-panel-engines", 1, 0, 1);
  args.panelHs = argNumber("sm8750-dpu-panel-hs", 0, 0, 1);
  args.panelTest = argNumber("sm8750-dpu-panel-test", 0, 0, 1000);
  return args;
}

}  // namespace sm8750dpu::slices
