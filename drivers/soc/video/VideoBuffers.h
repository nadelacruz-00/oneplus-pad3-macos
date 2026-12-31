// SPDX-License-Identifier: BSD-2-Clause-Patent
// Origin: https://github.com/lenzhang/UniXNU-xiaomipad8pro commit 3365412ecd7bfe63fd7a7c83e309a25c8bec6119
// Copyright (c) 2026 Leo Zhang.
// Dynamic VPU 3.5 session buffer layout for SM8750 (AVC, HEVC, VP9, AV1) up to kIovaLimit.
#pragma once
#include <stdint.h>
#include "VideoHw.h"
#include "VideoGeometry.h"

namespace sm8750video
{
namespace session
{
constexpr uint32_t kArenaBase = kIovaBase + kUcRegionBytes;
constexpr uint32_t kArenaBytes = uint32_t(kIovaLimit - kArenaBase);
// Two inputs, the persistent buffer, two sets of five scratch buffers, at most 20 DPB and 4 RAW.
constexpr unsigned kArenaPages = kArenaBytes / 4096, kSlots = 2 + 1 + 2 * 5 + 20 + 4;
// Linux iris_instance.h:17-18 (DEFAULT_WIDTH/DEFAULT_HEIGHT) & iris_vdec.c:32-33,229-232.
constexpr uint32_t kDefaultWidth = 320u, kDefaultHeight = 240u;
enum BufferType : uint32_t { Bitstream = 1, Raw = 2, Partial = 5, Dpb = 6, Bin = 7, Line = 8, Comv = 10, NonComv = 11, Persist = 12 };
constexpr uint32_t scratchType[5] = {Bin, Comv, NonComv, Line, Partial};
struct Buffer {
  uint32_t type = 0, index = 0, off = 0, capacity = 0, size = 0, port = 0;
  uint32_t extIova = 0;
  int extSlot = -1;
  uint32_t base = kArenaBase;
  bool queued = false, pendingRelease = false, readonly = false, released = false;
  uint32_t iova() const { return extIova ? extIova : base + off; }
};
struct Layout {
  Buffer buf[kSlots] = {};
  unsigned used = 0;
  uint32_t bytes = 0;
  caps::CodecId codec = caps::CodecId::Avc;
  unsigned dpbCount = 0;
  unsigned rawCount = 0;
  CodecGeometry geo;
  CodecGeometry initGeo;
  // Where the session's arena sits: its IOVA in the shared bank and the CPU's view of it.
  uint32_t iovaBase = kArenaBase;
  volatile uint8_t *cpu = nullptr;
  void place(uint32_t iova, volatile uint8_t *arena)
  {
    iovaBase = iova;
    cpu = arena;
    for (unsigned i = 0; i < used; ++i) buf[i].base = iova;
  }
  uint32_t arenaBytes() const {
    const uint64_t span = (uint64_t(bytes) + 0x1fffffull) & ~0x1fffffull;
    return bytes && span <= kArenaBytes ? uint32_t(span) : 0;
  }
  unsigned scratchCount() const { return 5; }
  unsigned maxN() const { return dpbCount; }
  uint32_t scratchSize(unsigned i, unsigned n, unsigned set = 1) const {
    return set == 0 ? initGeo.scratchBytes(i, n) : geo.scratchBytes(i, n);
  }
  uint32_t rawBytes() const { return geo.raw; }
  uint32_t dpbBytes() const { return geo.dpb; }
  uint32_t uvOffset() const { return geo.uvOffset; }
  uint32_t inputBytes() const { return geo.input; }
  uint32_t persistBytes() const { return geo.persist; }
  bool add(uint32_t type, unsigned index, uint32_t capacity, uint32_t port)
  {
    const uint64_t off = (uint64_t(bytes) + 16383ull) & ~16383ull;
    const uint64_t end = off + ((uint64_t(capacity) + 16383ull) & ~16383ull) + 16384ull;
    if (!capacity || used >= kSlots || end > kArenaBytes)
      return false;
    Buffer &b = buf[used++];
    b = Buffer{};
    b.base = iovaBase;
    b.type = type;
    b.index = index;
    b.off = uint32_t(off);
    b.capacity = capacity;
    b.size = capacity;
    b.port = port;
    bytes = uint32_t(end);
    return true;
  }
  bool initCodec(caps::CodecId id, uint32_t codedWidth, uint32_t codedHeight, uint32_t depth, uint32_t minDpb = 0)
  {
    used = bytes = 0;
    codec = id;
    if (!geo.configure(id, codedWidth, codedHeight, depth) ||
        !initGeo.configure(id, kDefaultWidth, kDefaultHeight, depth)) {
      geo = CodecGeometry{};
      initGeo = CodecGeometry{};
      return false;
    }

    // Determine target DPB/RAW capacities matching Linux iris_vpu_buffer.c:
    // - AV1: fixed 11 DPB (iris_vpu_dpb_count:2585-2586), 4 linear RAW (output_min_count:2379-2382)
    // - VP9: up to 16 DPB floored at 11 (venus/hfi_plat_bufs_v6.c:1166-1167), 4 linear RAW
    // - AVC/HEVC: when SPS maxDpb is known (minDpb > 0), target minDpb + 4
    //   (clamped [8, 20]) to cover Iris VPU 3.5 4-pipe headroom (observed on
    //   OPD2413: refs=16 -> firmware N=18, maxDpb=5 -> N=7) while avoiding
    //   16-DPB arena bloat on 4K/8K; keep floorDpb at max(4, capped) so 8K10
    //   streams near kArenaBytes (1532 MiB) degrade gracefully instead of
    //   failing before PSC. Keep 16 when minDpb is unspecified (0).
    unsigned wantDpb = 16u, floorDpb = 4u, wantRaw = 4u, floorRaw = 4u;
    if (id == caps::CodecId::Av1) {
      wantDpb = 11u;
      floorDpb = 11u;
      floorRaw = 2u;
    } else if (id == caps::CodecId::Vp9) {
      wantDpb = 16u;
      floorDpb = 11u;
      floorRaw = 2u;
    } else if (minDpb) {
      const unsigned capped = minDpb > 16u ? 16u : minDpb;
      const unsigned target = capped + 4u;
      floorDpb = capped < 4u ? 4u : capped;
      wantDpb = target < 8u ? 8u : (target > 20u ? 20u : target);
    } else {
      wantDpb = 16u;
      floorDpb = 4u;
    }

    for (unsigned d = wantDpb; d >= floorDpb; --d) {
      for (unsigned r = wantRaw; r >= floorRaw; --r) {
        dpbCount = d;
        rawCount = r;
        if (populate()) return true;
      }
    }
    used = bytes = 0;
    geo = CodecGeometry{};
    initGeo = CodecGeometry{};
    return false;
  }
  bool populate()
  {
    used = bytes = 0;
    if (!add(Bitstream, 0, inputBytes(), 1) || !add(Bitstream, 1, inputBytes(), 1) || !add(Persist, 0, persistBytes(), 0))
      return false;
    const caps::CodecCaps *ccaps = caps::findById(codec);
    if (!ccaps) return false;
    const unsigned initScratchN = ccaps->defaultMinOutput;
    const unsigned postScratchN = dpbCount > rawCount ? dpbCount : rawCount;
    for (unsigned set = 0; set < 2; ++set) {
      const unsigned n = set == 0 ? initScratchN : postScratchN;
      for (unsigned i = 0; i < scratchCount(); ++i) {
        const uint32_t sz = scratchSize(i, n, set);
        if (!sz) continue;
        if (!add(scratchType[i], set, sz, 1)) return false;
      }
    }
    const unsigned pairs = dpbCount < rawCount ? dpbCount : rawCount;
    for (unsigned i = 0; i < pairs; ++i)
      if (!add(Dpb, i, dpbBytes(), 2) || !add(Raw, i, rawBytes(), 2)) return false;
    for (unsigned i = pairs; i < dpbCount; ++i)
      if (!add(Dpb, i, dpbBytes(), 2)) return false;
    for (unsigned i = pairs; i < rawCount; ++i)
      if (!add(Raw, i, rawBytes(), 2)) return false;
    return arenaBytes() != 0;
  }
  Buffer *find(uint32_t type, uint32_t index)
  {
    for (unsigned i = 0; i < used; ++i)
      if (buf[i].type == type && buf[i].index == index)
        return &buf[i];
    return nullptr;
  }
  bool mapped(unsigned page) const
  {
    if (page >= arenaBytes() / 4096) return false;
    const uint32_t off = page * 4096;
    for (unsigned i = 0; i < used; ++i)
      if (off >= buf[i].off && off - buf[i].off < ((uint64_t(buf[i].capacity) + 4095) & ~4095ull))
        return true;
    return false;
  }
};
} // namespace session
} // namespace sm8750video
