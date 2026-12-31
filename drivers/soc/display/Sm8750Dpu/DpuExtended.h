// SPDX-License-Identifier: BSD-2-Clause-Patent
// The colours of 'w30r', MTLPixelFormatBGR10_XR: of a channel's ten bits 384 is black and 894 white, and what lies outside is cut off.
// The panel's VIG pipes take the range apart in their CSC, ahead of the UCSC that is True Tone's. The external output's DMA pipes have no
// CSC, and nobody else uses their UCSC.
// The CSC's words: Linux dpu_hw_util.c dpu_hw_csc_setup, dpu_hw_sspp.c dpu_hw_sspp_setup_csc10_opmode; its place: dpu_12_0_sm8750.h.
#pragma once
#include "DpuUcsc.h"

namespace sm8750dpu {
namespace extended {

constexpr uint32_t kBlack = 384, kCodes = 510, kTop = 1023;
constexpr uint32_t kCsc = 0x1a00, kCscOn = 1, kCscYuv = 2;
// S4.9, rounded up: white is white whether the block rounds or truncates.
constexpr uint32_t kGain = (kTop * 512 + kCodes - 1) / kCodes, kBias = (0u - kBlack) & 0xffffu;
// From +4: the matrix by rows, two in a word; the limits before and after it, the lower one in the upper half; the biases.
constexpr uint32_t kCscWords[17] = {kGain, 0, kGain, 0, kGain, kTop, kTop, kTop, kTop, kTop, kTop, kBias, kBias, kBias, 0, 0, 0};

constexpr ucsc::Words ucscWords()
{
  ucsc::Words r;
  r.w[0] = ucsc::kOn | ucsc::kConvert;
  const uint32_t gain = ucsc::half(int32_t(kTop * 65536ull / kCodes)), offset = ucsc::half(-int32_t(kBlack * 65536ull / kCodes));
  r.w[1] = gain;              // R: three gains and the offset
  r.w[2] = offset << 16;
  r.w[3] = gain << 16;        // G
  r.w[4] = offset << 16;
  r.w[6] = gain | offset << 16;   // B
  for (unsigned k = 7; k < kUcscWords; ++k) r.w[k] = ucsc::half(pcc::kOne) << 16;   // 0 to 1
  return r;
}

// Latched with the pipe's flush.
template <class Hw>
void program(Hw &hw, unsigned pipe, bool on)
{
  if (kPipes[pipe].vig) {
    const uint64_t csc = kMdp + kPipes[pipe].base + kCsc;
    for (unsigned i = 0; on && i < 17; ++i) hw.wr(csc + 4 + 4 * i, kCscWords[i]);
    hw.wr(csc, (hw.rd(csc) & ~(kCscOn | kCscYuv)) | (on ? kCscOn : 0));
    return;
  }
  constexpr ucsc::Words words = ucscWords();
  for (unsigned k = 1; on && k < kUcscWords; ++k) hw.wr(slices::ucscReg(pipe, 0, k), words.w[k]);
  hw.wr(slices::ucscReg(pipe, 0, 0), (hw.rd(slices::ucscReg(pipe, 0, 0)) & ~ucsc::kOwned) | (on ? words.w[0] : 0));
}

}  // namespace extended
}  // namespace sm8750dpu
