// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <new>

// A host peer's DMA arena spans the IOVA window, of which a session touches a few pages: calloc maps it zero-filled on
// first touch, where a vector writes every byte (0.8 s for the 1.5 GiB arena under AddressSanitizer).
struct ZeroPages {
  explicit ZeroPages(std::size_t bytes) : p(static_cast<uint8_t *>(std::calloc(bytes, 1))), n(bytes)
  {
    if (!p) throw std::bad_alloc();
  }
  ~ZeroPages() { std::free(p); }
  ZeroPages(const ZeroPages &) = delete;
  ZeroPages &operator=(const ZeroPages &) = delete;
  uint8_t *data() { return p; }
  uint8_t *begin() { return p; }
  uint8_t *end() { return p + n; }
  uint8_t &operator[](std::size_t i) { return p[i]; }

private:
  uint8_t *p;
  std::size_t n;
};
