// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host test of Sm8750GpuIdle.h: the DCVS screen rule's word.
#include "Sm8750GpuIdle.h"
#include <cstdio>
#include <cstdlib>

using namespace sm8750gpu;

static unsigned checks;
#define CHECK(x) do {++checks;if(!(x)){std::fprintf(stderr,"line %d: %s\n",__LINE__,#x);std::exit(1);}}while(0)

int main()
{
  // The screen word: bit 0 off, the changes counted above it; a repeat changes nothing.
  uint32_t w = 0;
  w = screenWord(w, false);
  CHECK(w == 0);
  w = screenWord(w, true);
  CHECK(w == 3);
  CHECK(screenWord(w, true) == 3);
  w = screenWord(w, false);
  CHECK(w == 4);
  w = screenWord(w, true);
  CHECK(w == 7 && (w & 1u) && (w >> 1) == 3);

  std::printf("PASS test_gpu_idle: %u checks\n", checks);
  return 0;
}
