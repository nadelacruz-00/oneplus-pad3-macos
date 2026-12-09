// SPDX-License-Identifier: BSD-2-Clause-Patent
// Origin: https://github.com/lenzhang/UniXNU-xiaomipad8pro commit 3365412ecd7bfe63fd7a7c83e309a25c8bec6119
// Copyright (c) 2026 Leo Zhang.
#pragma once
#include <stdint.h>
#include "Sm8750VideoVTContract.h"

namespace sm8750video { namespace vtsurface {
// Copy active samples through arbitrary destination segments (e.g. physical
// aperture runs from a prepared IOMemoryDescriptor) and clean+invalidate each
// written span before advancing, ending with one completion barrier.
// Padding inside a plane extent is safe to clean, but is never overwritten.
template<class Window,class Publisher>
inline bool copyAndPublishSegments(const native::Layout &l,uint64_t length,const uint8_t *src,
                                   const vtcontract::Surface &surface,Window &window,Publisher &publisher) {
  if(!src||!vtcontract::layout(l,length)||!vtcontract::surface(surface,l.width,l.height,l.format))return false;
  const uint64_t rowBytes=uint64_t(l.width)*(l.bitdepth==10?2:1);
  uint64_t segStart=0,segEnd=0,dirtyStart=0,dirtyEnd=0;
  uint8_t *segVa=nullptr;
  auto flush=[&]() {
    if(dirtyStart<dirtyEnd)publisher.clean(segVa+dirtyStart,dirtyEnd-dirtyStart);
    dirtyStart=segEnd-segStart;
    dirtyEnd=0;
  };
  auto copySpan=[&](uint64_t dstOff,const uint8_t *srcPtr,uint64_t rem) -> bool {
    while(rem) {
      if(dstOff<segStart||dstOff>=segEnd) {
        flush();
        uint8_t *va=nullptr;
        uint64_t segLen=0;
        if(!window(dstOff,va,segLen)||!va||!segLen)return false;
        if(segLen>surface.size-dstOff)segLen=surface.size-dstOff;
        segStart=dstOff;
        segEnd=dstOff+segLen;
        segVa=va;
        dirtyStart=segLen;
        dirtyEnd=0;
      }
      const uint64_t inSeg=dstOff-segStart;
      const uint64_t avail=segEnd-dstOff;
      const uint64_t take=rem<avail?rem:avail;
      memcpy(segVa+inSeg,srcPtr,size_t(take));
      if(inSeg<dirtyStart)dirtyStart=inSeg;
      if(inSeg+take>dirtyEnd)dirtyEnd=inSeg+take;
      dstOff+=take;
      srcPtr+=take;
      rem-=take;
    }
    return true;
  };
  for(unsigned p=0;p<2;++p) {
    const uint64_t rows=p?l.height/2:l.height;
    const uint64_t dstStride=surface.plane[p].stride;
    const uint64_t srcBase=p?l.uvOffset:l.yOffset;
    if(l.stride==rowBytes&&dstStride==rowBytes) {
      if(!copySpan(surface.plane[p].offset,src+srcBase,rows*rowBytes))return false;
    } else {
      for(uint64_t y=0;y<rows;++y)
        if(!copySpan(surface.plane[p].offset+y*dstStride,src+srcBase+y*l.stride,rowBytes))return false;
    }
    flush();
  }
  publisher.finish();
  return true;
}
// Native 27.3 external methods, not the similarly numbered trap ABI.
constexpr uint32_t WriteLock=2, WriteUnlock=3;
struct WriteRequest { uint32_t id,options,reserved; };
static_assert(sizeof(WriteRequest)==12,"IOSurface writable request ABI");
// The 27.3 lookup acquires a handle and a client-buffer reference. Its public
// framework drops these with trap4 then trap5; method56 then method1 are the
// equivalent external methods. Closing the user client also stops its task's
// creator authorization, so it is never a per-picture release operation.
constexpr uint32_t Invalidate = 56, Release = 1;
struct Lease {
  uint32_t id = 0;
  bool handle = false, buffer = false;
  bool held() const { return handle || buffer; }
  bool acquire(uint32_t value) {
    if (!value || held()) return false;
    id = value; handle = buffer = true; return true;
  }
  template<class Methods> bool dispose(Methods &methods) {
    // Attempt both even if invalidation fails. Keep failed obligations visible
    // until the worker's final client close; never overwrite them with a new ID.
    if (handle && methods.call(Invalidate, id) == 0) handle = false;
    if (buffer && methods.call(Release, id) == 0) buffer = false;
    if (!held()) id = 0;
    return !held();
  }
  void closed() { id = 0; handle = buffer = false; }
};
} }
