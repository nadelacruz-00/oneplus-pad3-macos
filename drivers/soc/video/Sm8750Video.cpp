// SPDX-License-Identifier: BSD-2-Clause-Patent
// Origin: https://github.com/lenzhang/UniXNU-xiaomipad8pro commit 3365412ecd7bfe63fd7a7c83e309a25c8bec6119
// Sm8750Video: SM8750's video core (SM8750 Iris, VPU 3.5: H.264/HEVC/VP9 decode, H.264/HEVC encode) for macOS 27, native at EL1.
// Facts and their sources: VideoHw.h.
//
// The core starts from cold for the first session and stays up for the later ones (VideoBringup.h); VideoToolbox reaches it through
// vt/, and it goes off and on with system sleep. It logs what Linux's iris driver logs: the core ready, a decoder or encoder opened
// and closed, the core off and on at sleep, and what failed, with the firmware's last debug lines beside a session's failure.
//   sm8750-video=N     not 0: the driver starts (without it, it declines in probe() and maps nothing)
//   sm8750-video-vt=1  VideoToolbox's sessions; without it nothing is reserved and no session can open
#include <IOKit/IOService.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOLib.h>
#include <LogLine.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOSubMemoryDescriptor.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <libkern/libkern.h>
#include <libkern/crypto/sha2.h>
#include <kern/thread.h>
#include <kern/sched_prim.h>
#include <kern/clock.h>
#include <pexpert/pexpert.h>
#include <sys/errno.h>
#include <sys/vnode.h>
#include <stdarg.h>
#define SM8750_SCM_LOCK_KERNEL 1
#include <Sm8750PowerContract.h>
#include <Sm8750ScmLock.h>
#include <Sm8750SmmuLock.h>
#include "BootArg.h"
#include "Sm8750RpmhVote.h"
extern "C" {
#include "Sm8750Scm.h"
// The shared multimedia votes (Sm8750MmVotes.h): MXC, MMCX and MM1 reference-counted with Sm8750Camera; the words are
// Sm8750Gpu's too (board/Sm8750Gpu.cpp).
extern volatile uint32_t sm8750_mm_votes_owner;
extern volatile uint32_t sm8750_mm_votes[32];
// Post-mortem breadcrumb (also in the console log): the last stage reached, negative when it failed there.
volatile int32_t sm8750_video_stage = 0;
}
#include "CmdDbCopy.h"
#include "VideoBringup.h"
#include "VideoIrq.h"
#include "VideoSleepGate.h"
#include "VideoEncSession.h"
#include "vt/Sm8750VideoNative.h"
#include "vt/Sm8750VideoVTContract.h"

extern "C" boolean_t pmap_valid_address(uint64_t);
extern "C" unsigned long gPhysBase, gPhysSize;
extern "C" proc_t kernproc;
// Resolve ArmCpu SPI exports as direct kernel imports (same pattern as Sm8750Gpu irq-platform.patch).
extern "C" IOReturn armcpu_spi_attach(uint32_t intid, bool edge, void (*handler)(void *), void *context,
                                      uint32_t *readback, uint64_t *router);
extern "C" IOReturn armcpu_spi_set_enabled(uint32_t intid, bool enabled);

namespace sm8750video {
bool managedPage(uint64_t pa) { return pmap_valid_address(pa); }
uint64_t dramEnd() { return gPhysBase + gPhysSize; }
}
using namespace sm8750video;

namespace {

extern "C" int sm8750_video_vt_attach(void);
extern "C" void sm8750_video_vt_release_surface_root(void);

void note(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void vnote(const char *fmt, va_list ap)
{
  erhai_log::vlogf("Sm8750Video: ", fmt, ap);
}
void note(const char *fmt, ...)
{
  va_list ap;
  va_start(ap, fmt);
  vnote(fmt, ap);
  va_end(ap);
}

// The stage word is the post-mortem breadcrumb; a line is written only for a stage that failed.
void stage(int32_t value, const char *what)
{
  sm8750_video_stage = value;
  if (value < 0) note("FAILED at stage %d: %s", -value, what);
}

// Explicit ldr/str, as Sm8750Dpu, Sm8750Audio and Sm8750Wifi do: every store comes from a general register, never wzr (Qualcomm's
// trapped SMMU registers need that).
inline uint32_t rd32(uintptr_t a)
{
  uint32_t v;
  __asm__ volatile("ldr %w0, [%1]" : "=r"(v) : "r"(a) : "memory");
  return v;
}
inline void wr32(uintptr_t a, uint32_t v) { __asm__ volatile("str %w0, [%1]" ::"r"(v), "r"(a) : "memory"); }
inline void dsb() { __asm__ volatile("dsb sy" ::: "memory"); }

uint64_t nowUs()
{
  uint64_t ns = 0;
  absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
  return ns / 1000;
}

// ------------------------------------------------------------------------------------------------ MMIO pages, mapped on demand
// Sm8750Dpu's scheme: a page is mapped (device memory, uncached) the first time one of its words is accessed. The search for a free
// SMMU bank reads one page per bank, and a page that cannot be mapped reads as all ones: "in use", never taken.
struct Page {
  uint64_t pa;
  IOMemoryMap *map;
  uintptr_t va;
};
constexpr unsigned kMaxPages = 160;
Page gPages[kMaxPages];
unsigned gPageCount;

uintptr_t pageVa(uint64_t pa)
{
  const uint64_t base = pa & ~0xfffull;
  for (unsigned i = 0; i < gPageCount; ++i)
    if (gPages[i].pa == base) return gPages[i].va;
  if (gPageCount == kMaxPages) return 0;
  IODeviceMemory *m = IODeviceMemory::withRange(base, 0x1000);
  IOMemoryMap *map = m ? m->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
  if (m) m->release();
  if (!map) return 0;
  gPages[gPageCount] = {base, map, uintptr_t(map->getVirtualAddress())};
  return gPages[gPageCount++].va;
}

uint32_t load(uint64_t pa)
{
  const uintptr_t va = pageVa(pa);
  return va ? rd32(va + uintptr_t(pa & 0xfff)) : 0xffffffffu;
}

void store(uint64_t pa, uint32_t v)
{
  const uintptr_t va = pageVa(pa);
  if (!va) return;
  wr32(va + uintptr_t(pa & 0xfff), v);
  dsb();
}

// ------------------------------------------------------------------------------------------------------ the secure world
// Sm8750Scm (MIT, a copy of Sm8750Power's): its own request mutex, and the kernel-wide secure-call lock around every yielding request
// (after the mutex: lock order SCM mutex -> hold mutex, docs/scm-lock.md) and once around the PAS sequence (scmHold).
Sm8750Scm gScm;
IOLock *gScmLock;
bool gScmReady;
uint64_t scmNowUs(void *) { return nowUs(); }
void scmSleepUs(void *, uint32_t us)
{
  if (us >= 1000) IOSleep(us / 1000);
  else IODelay(us);
}
SM8750_SCM_KERNEL_LOCK(gScmShared, Sm8750ScmTagVideo, "Sm8750Video");
void scmLock(void *)
{
  IOLockLock(gScmLock);
  sm8750_scm_kernel_take(&gScmShared);
}
void scmUnlock(void *)
{
  sm8750_scm_kernel_give(&gScmShared);
  IOLockUnlock(gScmLock);
}
const Sm8750ScmOps gScmOps = {nullptr, Sm8750ScmSmcInstruction, scmNowUs, scmSleepUs, scmLock, scmUnlock, nullptr, nullptr};
bool scmReady()
{
  if (gScmReady) return true;
  if (!gScmLock && !(gScmLock = IOLockAlloc())) return false;
  Sm8750ScmInit(&gScm, &gScmOps);
  gScm.budget_us = 30u * 1000u * 1000u;   // as Sm8750Power: an image's authentication can take longer than the default second
  gScmReady = true;
  return true;
}
// One secure call with a line before it and one after: a call that does not return leaves the first
// line last in the log. Ok means x0 == 0 and, for the calls that return a result, x1[31:0] == 0.
template <typename F>
int secure(const char *what, bool result, F call)
{
  if (!scmReady()) return -1;
  note("smc: %s: calling", what);
  Sm8750SmcResult r = {};
  const uint64_t t0 = nowUs();
  const Sm8750ScmStatus status = call(&r);
  const bool ok = status == Sm8750ScmOk && (!result || uint32_t(r.x1) == 0);
  note("smc: %s: %s (status %d, x0 %lld, x1 %#llx, %u SMCs: %u interrupted, %u wait-queue, %u busy; %llu us)", what, ok ? "ok" : "FAILED",
       int(status), (long long)r.x0, (unsigned long long)r.x1, r.calls, r.interrupted, r.waitq, r.busy,
       (unsigned long long)(nowUs() - t0));
  return ok ? 0 : 1;
}

// ------------------------------------------------------------------------------------------------------------ cache maintenance
void cleanToPoc(const void *start, uint64_t length)
{
  uint64_t ctr;
  __asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));
  const uintptr_t line = uintptr_t(4) << ((ctr >> 16) & 15);
  for (uintptr_t a = uintptr_t(start) & ~(line - 1); a < uintptr_t(start) + length; a += line) __asm__ volatile("dc civac, %0" ::"r"(a) : "memory");
  dsb();
}

// ------------------------------------------------------------------------------------------------------------- the kernel's Hw
struct KernelHw {
  // MMIO, time, the log
  uint32_t rd(uint64_t pa) { return load(pa); }
  void wr(uint64_t pa, uint32_t v) { store(pa, v); }
  void delayUs(uint32_t us) { IODelay(us); }
  void sleepMs(uint32_t ms) { IOSleep(ms); }
  uint64_t nowUs() { return ::nowUs(); }
  void note(const char *fmt, ...) __attribute__((format(printf, 2, 3)))
  {
    va_list ap;
    va_start(ap, fmt);
    vnote(fmt, ap);
    va_end(ap);
  }
  void stage(int n, const char *what) { ::stage(n, what); }
  void barrier() { dsb(); }
  void cleanToPoc(const void *p, uint64_t bytes) { ::cleanToPoc(p, bytes); }

  bool rpmhWrite(const rpmh::Cmd *cmds, unsigned n)
  {
    sm8750_rpmh_cmd batch[SM8750_MM_RESOURCES];
    for (unsigned i = 0; i < n; ++i) batch[i] = {cmds[i].addr, cmds[i].data, 1};
    return !sm8750_rpmh_write_batch(0, batch, n);
  }
  volatile uint32_t *mmWords() { return sm8750_mm_votes; }
  volatile uint32_t *mmLock() { return &sm8750_mm_votes_owner; }

  uint8_t *db = nullptr;   // kept
  const uint8_t *cmdDb()
  {
    if (!db && !(db = sm8750CmdDbCopy())) ::note("cmd-db: no copy");
    return db;
  }

  // Read the bundled firmware from the mounted project image via kernel VFS (same pattern as ErhaiTouch Nt36536.cpp).
  // It is mounted before launchd starts, so before any session.
  uint8_t *fwBuf = nullptr;
  uint32_t fwSize = 0;
  int fwRead(const uint8_t **bytes, uint64_t *size)
  {
    fwRelease();
    *bytes = nullptr;
    *size = 0;
    vfs_context_t ctx = vfs_context_kernel();
    vnode_t file = nullptr;
    int err = vnode_lookup(kFirmwareFsPath, 0, &file, ctx);
    if (err) {
      ::note("firmware: %s: vnode_lookup failed (errno %d)", kFirmwareFsPath, err);
      return err;
    }
    if (!vnode_isreg(file)) {
      vnode_put(file);
      ::note("firmware: %s: not a regular file", kFirmwareFsPath);
      return EINVAL;
    }
    uint8_t *buf = static_cast<uint8_t *>(IOMallocData(kFirmwareBytes));
    if (!buf) {
      vnode_put(file);
      return ENOMEM;
    }
    uint32_t off = 0;
    while (off < kFirmwareBytes) {
      const int want = int(kFirmwareBytes - off);
      int resid = want;
      err = vn_rdwr(UIO_READ, file, reinterpret_cast<caddr_t>(buf + off), want, off_t(off), UIO_SYSSPACE, 0,
                    vfs_context_ucred(ctx), &resid, kernproc);
      if (err) break;
      const int got = want - resid;
      if (got <= 0) {
        err = EFBIG;
        break;
      }
      off += uint32_t(got);
    }
    if (!err) {
      uint8_t extra = 0;
      int extraResid = 1;
      err = vn_rdwr(UIO_READ, file, reinterpret_cast<caddr_t>(&extra), 1, off_t(kFirmwareBytes), UIO_SYSSPACE, 0,
                    vfs_context_ucred(ctx), &extraResid, kernproc);
      if (!err && extraResid == 0) err = EFBIG;
    }
    vnode_put(file);
    if (err) {
      IOFreeData(buf, kFirmwareBytes);
      ::note("firmware: %s: read/size failed (errno %d, read %u/%u)", kFirmwareFsPath, err, off, kFirmwareBytes);
      return err;
    }
    uint8_t digest[32];
    sha256(buf, kFirmwareBytes, digest);
    if (!samePin(digest, kFirmwareSha256)) {
      IOFreeData(buf, kFirmwareBytes);
      ::note("firmware: %s: SHA-256 mismatch", kFirmwareFsPath);
      return EINVAL;
    }
    fwBuf = buf;
    fwSize = kFirmwareBytes;
    ::note("firmware: %s: ok (%u bytes)", kFirmwareFsPath, fwSize);
    *bytes = fwBuf;
    *size = fwSize;
    return 0;
  }
  void fwRelease()
  {
    if (fwBuf) {
      IOFreeData(fwBuf, fwSize);
      fwBuf = nullptr;
      fwSize = 0;
    }
  }
  void sha256(const uint8_t *p, uint64_t n, uint8_t out[32])
  {
    SHA256_CTX c;
    SHA256_Init(&c);
    SHA256_Update(&c, p, size_t(n));
    SHA256_Final(out, &c);
  }
  IOBufferMemoryDescriptor *meta = nullptr;
  uint8_t *fwMetadata(uint64_t bytes, uint64_t *phys)
  {
    fwMetadataFree();
    meta = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(kernel_task, IOOptionBits(kIODirectionInOut) | IOOptionBits(kIOMemoryPhysicallyContiguous),
                                                            bytes, 0x0000000ffffff000ull);
    if (!meta || meta->prepare() != kIOReturnSuccess) {
      if (meta) meta->release();
      meta = nullptr;
      return nullptr;
    }
    *phys = meta->getPhysicalSegment(0, nullptr, kIOMemoryMapperNone);
    ::note("firmware: metadata %llu bytes at %#llx", (unsigned long long)bytes, (unsigned long long)*phys);
    return static_cast<uint8_t *>(meta->getBytesNoCopy());
  }
  void fwMetadataFree()
  {
    if (!meta) return;
    meta->complete();
    meta->release();
    meta = nullptr;
  }
  IOMemoryMap *carveMap = nullptr;
  volatile uint8_t *carveoutMap(uint64_t pa, uint64_t bytes)
  {
    IODeviceMemory *m = IODeviceMemory::withRange(pa, bytes);
    carveMap = m ? m->map(kIOMapAnywhere | kIOMapWriteCombineCache) : nullptr;
    if (m) m->release();
    return carveMap ? reinterpret_cast<volatile uint8_t *>(carveMap->getVirtualAddress()) : nullptr;
  }
  void carveoutUnmap()
  {
    if (carveMap) carveMap->release();
    carveMap = nullptr;
  }

  // The secure calls (each logged before and after).
  void scmHold(bool take)
  {
    if (take) {
      const int result = sm8750_scm_kernel_take(&gScmShared);
      if (result == Sm8750ScmLockTakenOver)
        ::note("secure-call lock: TAKEN OVER before the PAS 9 sequence (the previous holder exceeded its bound)");
    } else {
      sm8750_scm_kernel_give(&gScmShared);
    }
  }
  int scmPasInit(uint64_t metaPhys)
  {
    return secure("PAS init_image(9)", true, [&](Sm8750SmcResult *r) { return Sm8750ScmPasInitImage(&gScm, kPasId, metaPhys, r); });
  }
  int scmPasMemSetup(uint64_t pa, uint64_t bytes)
  {
    return secure("PAS mem_setup(9)", true, [&](Sm8750SmcResult *r) { return Sm8750ScmPasMemSetup(&gScm, kPasId, pa, bytes, r); });
  }
  int scmPasAuth()
  {
    return secure("PAS auth_and_reset(9)", true, [&](Sm8750SmcResult *r) { return Sm8750ScmPasAuthAndReset(&gScm, kPasId, r); });
  }
  int scmMpVideoVar(uint32_t a, uint32_t b, uint32_t c, uint32_t d)
  {
    const uint64_t args[4] = {a, b, c, d};
    return secure("MP_VIDEO_VAR (0x42000c08)", true, [&](Sm8750SmcResult *r) {
      return Sm8750ScmCall(&gScm, kScmMpVideoVar, SM8750_SCM_ARGS(kScmMpVideoVarArgs, 0, 0, 0, 0), args, r);
    });
  }
  int scmPasShutdown()
  {
    const uint64_t args[4] = {kPasId, 0, 0, 0};
    return secure("PAS shutdown(9)", true, [&](Sm8750SmcResult *r) {
      return Sm8750ScmCall(&gScm, SM8750_SCM_FID(0, Sm8750ScmSvcPil, kScmPilShutdownCmd), SM8750_SCM_ARGS(1, 0, 0, 0, 0), args, r);
    });
  }
  int scmRemoteState(uint32_t state)
  {
    return secure(state ? "SET_REMOTE_STATE(1, 0)" : "SET_REMOTE_STATE(0, 0)", true,
                  [&](Sm8750SmcResult *r) { return Sm8750ScmPasSetRemoteState(&gScm, state, 0, r); });
  }

  // Prepared XNU owners; coherent SMMU bank shares cacheable Normal WB-RWA ISH views directly.
  IOBufferMemoryDescriptor *ucMem = nullptr, *tableMem = nullptr;
  bool ucPrepared = false, tablePrepared = false;
  // One session's arena and its pages' physical addresses.
  struct ArenaOwner {
    IOBufferMemoryDescriptor *arenaMem = nullptr;
    uint64_t *pagesBuf = nullptr;
    uint64_t pagesBytes = 0;
    bool arenaPrepared = false;
  };
  void dmaOwners(const char *stage)
  {
    ::note("V9h boot reservation owners %s UC %u tables %u prepared %u/%u coherent 1", stage, unsigned(ucMem != nullptr),
           unsigned(tableMem != nullptr), unsigned(ucPrepared), unsigned(tablePrepared));
  }
  uint32_t tableAllocatedBytes = 0;
  bool dmaAllocCore(Dma &d)
  {
    if (ucMem || tableMem || d.uc || d.tables) return false;
    const uint64_t bytes = (uint64_t(kUcBytes) + 4096 + 0x3fff) & ~0x3fffull;
    const uint64_t tableBytes = (vsmmu::kMaxSessionTablePages * 4096ull + 16383) & ~16383ull;
    ucMem = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(kernel_task, IOOptionBits(kIODirectionInOut), bytes, 0x0000000ffffff000ull);
    tableMem = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(kernel_task,
        IOOptionBits(kIODirectionInOut) | IOOptionBits(kIOMemoryPhysicallyContiguous), tableBytes, 0x0000000fffffc000ull);
    if (!ucMem || !tableMem) {
      ::note("core DMA allocation refused UC %u tables %u", unsigned(ucMem != nullptr), unsigned(tableMem != nullptr));
      dmaFree(d);
      return false;
    }
    ucPrepared = ucMem->prepare() == kIOReturnSuccess;
    tablePrepared = tableMem->prepare() == kIOReturnSuccess;
    if (!ucPrepared || !tablePrepared) {
      dmaFree(d);
      return false;
    }
    uint8_t *cached = static_cast<uint8_t *>(ucMem->getBytesNoCopy());
    d.tables = static_cast<uint64_t *>(tableMem->getBytesNoCopy());
    IOByteCount tableSegment = 0;
    d.tablesPa = tableMem->getPhysicalSegment(0, &tableSegment, kIOMemoryMapperNone);
    bool ok = cached && d.tables && d.tablesPa && tableSegment >= tableBytes;
    if (ok) {
      bzero(cached, bytes);
      bzero(d.tables, tableBytes);
      for (unsigned i = 0; ok && i < vsmmu::kUcPages; ++i) {
        IOByteCount segment = 0;
        d.pages[i] = ucMem->getPhysicalSegment(4096ull * i, &segment, kIOMemoryMapperNone);
        ok = segment >= 4096 && (d.pages[i] & 4095) == 0 && managedPage(d.pages[i]);
      }
      d.scratch = ucMem->getPhysicalSegment(kUcBytes, nullptr, kIOMemoryMapperNone);
      ok = ok && (d.scratch & 4095) == 0 && managedPage(d.scratch);
      for (unsigned i = 0; ok && i < tableBytes / 4096; ++i)
        ok = ((d.tablesPa + 4096ull * i) & 4095) == 0 && managedPage(d.tablesPa + 4096ull * i);
    }
    d.uc = ok ? reinterpret_cast<volatile uint32_t *>(cached) : nullptr;
    if (!ok) {
      dmaFree(d);
      return false;
    }
    tableAllocatedBytes = uint32_t(tableBytes);
    dsb();
    ::note("dma: core UC %u bytes (%u pages, first %#llx), table %#llx (%llu pages)",
           kUcBytes, vsmmu::kUcPages, (unsigned long long)d.pages[0],
           (unsigned long long)d.tablesPa, (unsigned long long)(tableBytes / 4096));
    return true;
  }
  bool dmaAllocArena(const Dma &d, Arena &a, uint32_t arenaBytes)
  {
    if (a.owner || a.cpu || !arenaBytes || (arenaBytes & 4095u) || !d.uc || !d.tablesPa) return false;
    auto *o = new ArenaOwner;
    if (!o) return false;
    a.owner = o;
    static constexpr uint64_t arenaPhysicalMask = 0x0000000ffffff000ull;
    const unsigned arenaPages = arenaBytes / 4096;
    const uint64_t pagesBytes = uint64_t(arenaPages) * sizeof(uint64_t);
    o->pagesBuf = static_cast<uint64_t *>(IOMalloc(pagesBytes));
    o->pagesBytes = o->pagesBuf ? pagesBytes : 0;
    o->arenaMem = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(kernel_task, IOOptionBits(kIODirectionInOut), arenaBytes, arenaPhysicalMask);
    if (!o->pagesBuf || !o->arenaMem) {
      ::note("V11 arena allocation refused bytes %u ledger %llu owners ledger %u arena %u",
             arenaBytes, (unsigned long long)pagesBytes, unsigned(o->pagesBuf != nullptr), unsigned(o->arenaMem != nullptr));
      dmaFreeArena(a);
      return false;
    }
    o->arenaPrepared = o->arenaMem->prepare() == kIOReturnSuccess;
    uint8_t *arenaCached = o->arenaPrepared ? static_cast<uint8_t *>(o->arenaMem->getBytesNoCopy()) : nullptr;
    if (!arenaCached) {
      dmaFreeArena(a);
      return false;
    }
    bzero(o->pagesBuf, pagesBytes);
    bzero(arenaCached, arenaBytes);
    a.pages = o->pagesBuf;
    a.bytes = arenaBytes;
    bool ok = true;
    for (unsigned i = 0; ok && i < arenaPages;) {
      IOByteCount segment = 0;
      const uint64_t pa = o->arenaMem->getPhysicalSegment(4096ull * i, &segment, kIOMemoryMapperNone);
      if (segment < 4096 || (pa & 4095ull)) {
        ok = false;
        break;
      }
      const uint64_t run64 = segment / 4096;
      const unsigned run = run64 > (arenaPages - i) ? (arenaPages - i) : unsigned(run64);
      for (unsigned k = 0; k < run; ++k) a.pages[i + k] = pa + 4096ull * k;
      i += run;
    }
    a.cpu = ok ? reinterpret_cast<volatile uint8_t *>(arenaCached) : nullptr;
    if (!ok || !a.cpu) {
      dmaFreeArena(a);
      return false;
    }
    dsb();
    return true;
  }
  void dmaFreeArena(Arena &a)
  {
    auto *o = static_cast<ArenaOwner *>(a.owner);
    if (o) {
      if (o->arenaMem) { if (o->arenaPrepared) o->arenaMem->complete(); o->arenaMem->release(); }
      if (o->pagesBuf) IOFree(o->pagesBuf, o->pagesBytes);
      delete o;
    }
    a = Arena{};
  }
  IOMemoryDescriptor *arenaMemory(const Arena &a) const
  {
    const auto *o = static_cast<const ArenaOwner *>(a.owner);
    return o ? o->arenaMem : nullptr;
  }
  void dmaFree(Dma &d)
  {
    if (ucMem) { if (ucPrepared) ucMem->complete(); ucMem->release(); }
    if (tableMem) { if (tablePrepared) tableMem->complete(); tableMem->release(); }
    ucMem = tableMem = nullptr;
    ucPrepared = tablePrepared = false;
    tableAllocatedBytes = 0;
    d.uc = nullptr; d.tables = nullptr; d.tablesPa = 0;
  }

};

KernelHw gHw;
Bringup<KernelHw> gBringup(gHw);

// The interrupt state (DT interrupts = <GIC_SPI 174 IRQ_TYPE_LEVEL_HIGH>, INTID 206).
// Mirrors Linux drivers/media/platform/qcom/iris/ (iris_vpu_interrupt_init,
// iris_vpu_clear_interrupt, iris_vpu_watchdog, iris_hfi_isr_handler): primary handler
// only acknowledges/clears the hardware interrupt and wakes the VT worker thread;
// queue reads and frame copies stay in the worker.
struct IrisIrq {
  uintptr_t statusVa = 0;   // kIris + kWrapperIntrStatus (0x0aab000c)
  uintptr_t maskVa = 0;     // kIris + kWrapperIntrMask (0x0aab0010)
  uintptr_t clearVa = 0;    // kIris + kCpuCsA2hSoftIntClr (0x0aaa001c)
  bool tried = false;
  bool attached = false;
  uint32_t readback = 0;
  uint64_t router = 0;
  volatile uint32_t active = 0;
  volatile uint32_t inFlight = 0;
  volatile uint32_t watchdog = 0;
  volatile uint32_t stormed = 0;
  volatile uint32_t stormLogged = 0;
  volatile uint32_t eventGen = 0;
  volatile uint64_t count = 0;
  volatile uint64_t spurious = 0;
  video_irq::Storm storm;      // primary handler only (one CPU at a time for a level SPI)
  uint64_t ticks100ms = 0;
  uint32_t stormStatus = 0;    // WRAPPER_INTR_STATUS the stuck line showed
};
IrisIrq gIrisIrq;

void irisWake()
{
  __atomic_add_fetch(&gIrisIrq.eventGen, 1u, __ATOMIC_SEQ_CST);
  thread_wakeup_prim((event_t)(uintptr_t)&gIrisIrq.eventGen, FALSE, THREAD_AWAKENED);
}

// Primary interrupt context (ArmCpu.cpp, before EOI): must not allocate, sleep or log.
// Mirrors Linux iris_vpu_clear_interrupt() and iris_vpu_watchdog() (iris_vpu_common.c).
void irisPrimaryIrq(void *)
{
  IrisIrq &q = gIrisIrq;
  __atomic_add_fetch(&q.inFlight, 1u, __ATOMIC_SEQ_CST);
  if (!__atomic_load_n(&q.active, __ATOMIC_SEQ_CST) || !q.statusVa || !q.clearVa) {
    armcpu_spi_set_enabled(kIrisIntid, false);
    dsb();
    __atomic_sub_fetch(&q.inFlight, 1u, __ATOMIC_SEQ_CST);
    return;
  }
  const uint32_t status = rd32(q.statusVa);
  const uint32_t wd = status & kWrapperIntrA2hWd;
  if (wd) {
    // Mirror Linux iris_hfi_isr_handler / iris_vpu_watchdog: keep IRQ masked and
    // disabled once watchdog fires so the level-high SPI cannot re-trigger.
    __atomic_fetch_or(&q.watchdog, wd, __ATOMIC_RELEASE);
    __atomic_store_n(&q.active, 0u, __ATOMIC_SEQ_CST);
    wr32(q.maskVa, rd32(q.maskVa) | kWrapperIntrA2hCpu | kWrapperIntrA2hWd);
    wr32(q.clearVa, kClearXtensa2HostIntr);
    dsb();
    armcpu_spi_set_enabled(kIrisIntid, false);
    dsb();
    __atomic_fetch_add(&q.count, 1u, __ATOMIC_RELAXED);
    irisWake();
    __atomic_sub_fetch(&q.inFlight, 1u, __ATOMIC_SEQ_CST);
    return;
  }
  wr32(q.clearVa, kClearXtensa2HostIntr);
  dsb();
  // A message raised again right after the clear asserts the line anew: handled, not spurious.
  const bool handled = status & kWrapperIntrA2hCpu;
  if (handled) {
    __atomic_fetch_add(&q.count, 1u, __ATOMIC_RELAXED);
    irisWake();
  } else {
    __atomic_fetch_add(&q.spurious, 1u, __ATOMIC_RELAXED);
  }
  if (q.storm.note(handled, mach_absolute_time(), q.ticks100ms)) {
    q.stormStatus = status;
    __atomic_store_n(&q.stormed, 1u, __ATOMIC_RELEASE);
    __atomic_store_n(&q.active, 0u, __ATOMIC_SEQ_CST);
    wr32(q.maskVa, rd32(q.maskVa) | kWrapperIntrA2hCpu | kWrapperIntrA2hWd);
    dsb();
    armcpu_spi_set_enabled(kIrisIntid, false);
    dsb();
    irisWake();
  }
  __atomic_sub_fetch(&q.inFlight, 1u, __ATOMIC_SEQ_CST);
}

// Called in thread context once the core is powered and PAS 9 + HFI are up.
// Mirrors Linux iris_vpu_interrupt_init() (iris_vpu_common.c): unmask A2HCPU and A2HWD
// in WRAPPER_INTR_MASK after clearing any stale A2H status from cold bring-up.
void irisIrqEnable()
{
  IrisIrq &q = gIrisIrq;
  if (q.tried) {
    if (q.attached && q.maskVa && q.clearVa && !__atomic_load_n(&q.active, __ATOMIC_ACQUIRE)) {
      wr32(q.clearVa, kClearXtensa2HostIntr);
      q.storm = {};
      __atomic_store_n(&q.stormed, 0u, __ATOMIC_RELEASE);
      __atomic_store_n(&q.stormLogged, 0u, __ATOMIC_RELEASE);
      __atomic_store_n(&q.active, 1u, __ATOMIC_SEQ_CST);
      wr32(q.maskVa, rd32(q.maskVa) & ~(kWrapperIntrA2hCpu | kWrapperIntrA2hWd));
      dsb();
      armcpu_spi_set_enabled(kIrisIntid, true);
      dsb();
    }
    return;
  }
  q.tried = true;
  const uintptr_t wrapPage = pageVa(kIris + kWrapperIntrStatus);
  const uintptr_t cpuPage = pageVa(kIris + kCpuCsA2hSoftIntClr);
  if (!wrapPage || !cpuPage) {
    note("irq: cannot map WRAPPER/CPU_CS pages; progress-timeout fallback only");
    return;
  }
  q.statusVa = wrapPage + uintptr_t((kIris + kWrapperIntrStatus) & 0xfff);
  q.maskVa = wrapPage + uintptr_t((kIris + kWrapperIntrMask) & 0xfff);
  q.clearVa = cpuPage + uintptr_t((kIris + kCpuCsA2hSoftIntClr) & 0xfff);
  const uint32_t stale = rd32(q.statusVa);
  wr32(q.clearVa, kClearXtensa2HostIntr);
  const uint32_t maskBefore = rd32(q.maskVa);
  wr32(q.maskVa, maskBefore | kWrapperIntrA2hCpu | kWrapperIntrA2hWd);
  dsb();
  const IOReturn rc = armcpu_spi_attach(kIrisIntid, false, irisPrimaryIrq, nullptr, &q.readback, &q.router);
  // Group 1 (bit 0), enabled (bit 1), level-triggered (bit 2 == 0).
  if (rc != kIOReturnSuccess || (q.readback & 0x7u) != 0x3u) {
    if (rc == kIOReturnSuccess) armcpu_spi_set_enabled(kIrisIntid, false);
    note("irq: SPI %u (INTID %u, level) attach refused rc %#x readback %#x router %#llx; progress-timeout fallback only",
         kIrisSpi, kIrisIntid, unsigned(rc), q.readback, (unsigned long long)q.router);
    return;
  }
  q.attached = true;
  q.storm = {};
  nanoseconds_to_absolutetime(100000000ull, &q.ticks100ms);
  __atomic_store_n(&q.active, 1u, __ATOMIC_SEQ_CST);
  wr32(q.maskVa, maskBefore & ~(kWrapperIntrA2hCpu | kWrapperIntrA2hWd));
  dsb();
  note("irq: SPI %u (INTID %u, level) attached readback %#x router %#llx stale %08x mask %08x->%08x",
       kIrisSpi, kIrisIntid, q.readback, (unsigned long long)q.router, stale, maskBefore, rd32(q.maskVa));
}

// Quiesce SPI 174 before PAS shutdown / power-off (mirrors Linux iris_vpu_disable_irq).
void irisIrqDisable(const Bringup<KernelHw> &core)
{
  IrisIrq &q = gIrisIrq;
  __atomic_store_n(&q.active, 0u, __ATOMIC_SEQ_CST);
  if (q.attached) {
    armcpu_spi_set_enabled(kIrisIntid, false);
    dsb();
  }
  if (q.maskVa && core.power.controllerReadable() && !core.watchdogSeen && !core.failure) {
    wr32(q.maskVa, rd32(q.maskVa) | kWrapperIntrA2hCpu | kWrapperIntrA2hWd);
    dsb();
  }
  video_irq::quiesce(q.inFlight, [] { __asm__ volatile("yield"); });
}

// The boot-lifetime core is shared by up to vload::kMaxSessions sessions (iris core->instances). gCoreLock serializes
// the core, the HFI queues and every session's state; a session's frames are read by its worker outside it.
struct NativeOwner {
  Lease lease;
  session::DecSession<Bringup<KernelHw>> tx;
  IOMemoryDescriptor *loans[stream::Raws] = {};
  bool loanActive[stream::Raws] = {};
  codec::Config config;
  diagnostic::History history;
  int error = 0;
  uint64_t openedUs = 0;   // prepare()'s entry: the close line reports the session's duration from it
  bool prepared = false, attempted = false, residentCleanReject = false;
  bool gone = false;   // the core went off beneath the session
  NativeOwner() : tx(gBringup, lease.layout) {}
};
struct NativeEncOwner {
  Lease lease;
  session::EncSession<Bringup<KernelHw>> tx;
  int error = 0;
  bool prepared = false, attempted = false, residentCleanReject = false;
  bool gone = false;   // the core went off beneath the session
  NativeEncOwner() : tx(gBringup, lease.layout) {}
};
IOLock *gCoreLock;
SleepGate gSleep;
bool gPmJoined;
vload::Sessions gSessions;
NativeOwner *gDecoders[vload::kMaxSessions];
NativeEncOwner *gEncoders[vload::kMaxSessions];
IOService *gVideoService;
session::Observation gPreviousNative;
bool gTimeoutCaptured=false;
// Independent of the session lifetime. IOLog also reaches the event-window export.
struct SnapshotText {
  char text[32768]={};
  unsigned used=0;
  bool truncated=false;
  void note(const char *fmt,...) __attribute__((format(printf,2,3))) {
    char line[480];va_list ap;va_start(ap,fmt);vsnprintf(line,sizeof line,fmt,ap);va_end(ap);
    ::note("%s",line);
    if(used>=sizeof text-1){truncated=true;return;}
    const int n=snprintf(text+used,sizeof text-used,"Sm8750Video: %s\n",line);
    if(n<0||unsigned(n)>=sizeof text-used){truncated=true;used=sizeof text-1;}
    else used+=unsigned(n);
  }
} gTimeoutText;
diagnostic::Hardware gTimeoutHardware;
session::Observation gTimeoutCurrent;
void nativeSnapshot(NativeOwner &owner, bool sampleMmio)
{
  if(gTimeoutCaptured)return;
  gTimeoutCaptured=true;
  // All sampling precedes formatting/logging and any worker error cleanup.
  gTimeoutCurrent=owner.tx.observation();
  gTimeoutHardware.capture(gBringup,sampleMmio);
  auto &s=gTimeoutText;
  s.note("V6f native owner prepared %u attempted %u sessions %u serial %u previous-valid %u",
    unsigned(owner.prepared),unsigned(owner.attempted),gBringup.leaseCount(),gSessions.serial,unsigned(gPreviousNative.sid!=0));
  session::printTimeoutObservation(s,gTimeoutHardware,gPreviousNative,gTimeoutCurrent,owner.history);
  gBringup.printFwLines(s);
  const bool exported=gVideoService&&gVideoService->setProperty("sm8750-video-first-error",s.text);
  ::note("V6f snapshot exported IORegistry %u bytes %u truncated %u",unsigned(exported),s.used,unsigned(s.truncated));
}
void nativeTimeoutSnapshot(void *context,const session::DecSession<Bringup<KernelHw>> &)
{
  nativeSnapshot(*static_cast<NativeOwner *>(context),true);
}

void nativeStartTrace(Bringup<KernelHw> &core, uint32_t sid, bool resident, int rc)
{
  if (rc || !core.power.ccReadable() || !core.power.controllerReadable())
    note("V9h session start %08x resident %u registers-unavailable rc %d",sid,unsigned(resident),rc);
}

// Under gCoreLock: any session, failed ones too, for what they still need. What uses the hardware calls gSessions.take().
NativeOwner *decoder(uint32_t sid)
{
  const int i = gSessions.index(sid);
  return i < 0 ? nullptr : gDecoders[i];
}
NativeEncOwner *encoder(uint32_t sid)
{
  const int i = gSessions.index(sid);
  return i < 0 ? nullptr : gEncoders[i];
}
struct CoreHold : SleepGate::Hold {
  CoreHold() : Hold(gCoreLock, gSleep) {}
};
// Runs work on a kernel thread of its own and returns its result. A cold start reads the firmware from a file, and with the file system
// below it that does not fit into the 16 KiB stack of the system call that opens a session.
template <typename Work> int onOwnStack(const Work &work)
{
  struct Call { const Work &work; int rc; bool done; } call{work, 0, false};
  const thread_continue_t body = [](void *argument, wait_result_t) {
    auto &c = *static_cast<Call *>(argument);
    const int rc = c.work();
    IOLockLock(gCoreLock);
    c.rc = rc;
    c.done = true;
    IOLockWakeup(gCoreLock, &c, true);
    IOLockUnlock(gCoreLock);
    thread_terminate(current_thread());
  };
  thread_t thread = nullptr;
  if (kernel_thread_start(body, &call, &thread) != KERN_SUCCESS) return kErrNoMemory;
  thread_deallocate(thread);
  IOLockLock(gCoreLock);
  while (!call.done) IOLockSleep(gCoreLock, &call, THREAD_UNINT);
  IOLockUnlock(gCoreLock);
  return call.rc;
}
// The busy budget is what VideoToolbox must hear as "not available now", so its caller decodes in software.
int nativeStatus(int rc) { return rc == kErrBusy ? -16 : rc; }

// Brings the core up for the first session, then maps this session's arena. kErrBusy and kErrNoMemory are refused before any
// hardware or HFI is touched.
int bringUp(Lease &lease, uint32_t sid)
{
  auto &core = gBringup;
  if (core.failure) return core.failure;
  int rc = core.admit(lease);
  const bool resident = core.firstHfi;
  if (!rc && !resident) rc = core.run();
  if (!rc) rc = core.prepareResidentSession(lease);
  if (!rc) irisIrqEnable();
  nativeStartTrace(core, sid, resident, rc);
  return rc;
}
int coreError()
{
  const auto &core = gBringup;
  return core.rep.error ? core.rep.error : core.watchdogSeen ? kErrWatchdog : core.rep.fsr ? kErrFault : core.failure;
}
// The core failed (firmware, watchdog, SMMU): as in Linux's iris_sys_error_handler every session ends and the core goes off, and the next
// session starts it from cold. False when it did not go off: then what it may still write to stays, and no session opens.
bool restartCore(int rc)
{
  auto &core = gBringup;
  irisIrqDisable(core);
  for (auto *o : gDecoders)
    if (o && !o->gone) {
      if (!o->error) o->error = rc;
      o->tx.fail(rc);
    }
  for (auto *o : gEncoders)
    if (o && !o->gone) {
      if (!o->error) o->error = rc;
      o->tx.fail(rc);
    }
  irisWake();
  if (core.teardown()) return false;
  for (auto *o : gDecoders) if (o) o->gone = true;
  for (auto *o : gEncoders) if (o) o->gone = true;
  __atomic_store_n(&gIrisIrq.watchdog, 0u, __ATOMIC_RELEASE);
  core.router.fatal = 0;
  note("the video core failed (%d) and is off; sessions %u", rc, core.leaseCount());
  return true;
}
bool cleanReject(int rc)
{
  const auto &core = gBringup;
  return (rc == kErrBusy || rc == kErrNoMemory) && !core.watchdogSeen && !core.rep.fsr && !core.failure;
}

}  // namespace

extern "C" bool sm8750_video_native_ready(void)
{
  return gCoreLock && gBringup.dmaHeld;
}

extern "C" int sm8750_video_native_open(uint32_t *sessionId)
{
  if (!sm8750_video_native_ready()) return -45;
  int rc;
  unsigned open;
  {
    CoreHold hold;
    rc = gBringup.failure && !restartCore(gBringup.failure) ? -45 : gSessions.acquire(sessionId);
    open = gBringup.leaseCount();
  }
  if (rc) note("V5 native reserve result %d session %08x sessions %u", rc, rc ? 0 : *sessionId, open);
  return rc;
}

static int prepareDecoder(uint32_t sid, const codec::Config *format)
{
  // All work here depends on the validated format, not an access unit. VT's
  // synchronous StartSession must finish it before item/window eligibility.
  if (!format || !codec::nativeAdmitted(*format)) return -22;
  CoreHold hold;
  const int index = gSessions.index(sid);
  if (index < 0 || gDecoders[index] || gEncoders[index]) return -22;
  auto *owner = new NativeOwner;
  if (!owner) return kErrNoMemory;
  gDecoders[index] = owner;
  owner->openedUs = nowUs();
  owner->config = *format;
  owner->tx.timeoutObserver=nativeTimeoutSnapshot;owner->tx.observerContext=owner;
  owner->tx.history=&owner->history;
  owner->tx.sessionId=sid;
  owner->tx.initialRawCount=0;
  const uint32_t align = format->codecAlign();
  const uint32_t codedWidth = caps::codedAlignUp(format->s.codedWidth, align);
  const uint32_t codedHeight = caps::codedAlignUp(format->s.codedHeight, align);
  const auto *ccaps = caps::findById(format->codec());
  auto &d = owner->lease.demand;
  d.kind = format->format();
  d.kindLimit = ccaps->maxSessions;
  d.mbpf = vload::mbpf(codedWidth, codedHeight);
  d.fps = vload::kMaximumFps;
  d.decoder = true;
  int rc = owner->lease.layout.initCodec(format->codec(), codedWidth, codedHeight, format->depth, format->dpbFrames())
               ? kOk : kErrNoMemory;
  if (!rc) {
    owner->tx.activeWidth = format->s.width;
    owner->tx.activeHeight = format->s.height;
    d.stage = owner->tx.hfiStageValue();
    rc = bringUp(owner->lease, sid);
  }
  owner->residentCleanReject = cleanReject(rc);
  owner->prepared = rc == 0;
  if (!rc) {
    owner->tx.expectedPoc = format->s.pocType;
    owner->tx.expectedProfile = format->hfiProfile();
    owner->tx.expectedLevel = format->hfiLevel();
    owner->tx.expectedDepth = format->depth;
    owner->tx.expectedTier = format->hfiTier();
    owner->tx.psc.poc = owner->tx.expectedPoc;
    owner->tx.psc.profile = owner->tx.expectedProfile;
    owner->tx.psc.level = owner->tx.expectedLevel;
    owner->tx.psc.depth = (format->depth << 16) | format->depth;
    owner->tx.psc.tier = format->hfiTier();
    owner->tx.psc.n = ccaps->defaultMinOutput;
    owner->tx.psc.resolution = (codedWidth << 16) | codedHeight;
    owner->tx.psc.crop[0] = (format->s.left << 16) | format->s.top;
    owner->tx.psc.crop[1] = ((format->s.right + codedWidth - format->s.codedWidth) << 16) |
                            (format->s.bottom + codedHeight - format->s.codedHeight);
    owner->tx.psc.color = format->s.color;
    owner->tx.initialPsc = owner->tx.psc;
    owner->attempted = true;
    rc = owner->tx.prepareInput();
  }
  if (rc && !owner->residentCleanReject) { owner->error = rc; nativeSnapshot(*owner, false); }
  if (rc)
    note("V9j eager-session input-ready session %08x status %d elapsed-us %llu before-dsta-reply 1 ETB %u",
         sid, rc, (unsigned long long)(nowUs() - owner->openedUs), owner->tx.r.etb);
  return nativeStatus(rc);
}

extern "C" int sm8750_video_native_prepare(uint32_t sid, const codec::Config *format)
{
  return sm8750_video_native_ready() ? onOwnStack([&] { return prepareDecoder(sid, format); }) : -22;
}

extern "C" int sm8750_video_native_submit(uint32_t sid, const uint8_t *bytes, uint32_t size, uint64_t token, bool shown)
{
  if (!sm8750_video_native_ready() || !bytes || !size) return -22;
  CoreHold hold;
  NativeOwner *owner;
  if (const int failed = gSessions.take(gDecoders, sid, owner)) return failed;
  if (!owner->prepared || size > owner->lease.layout.inputBytes()) return -22;
  auto &d = owner->lease.demand;
  const uint64_t cycles = d.cycles();
  d.queued(nowUs(), size);
  if (d.cycles() != cycles) (void)gBringup.retune();
  int rc = 0;
  if (!owner->tx.r.etb) {
    if (!owner->tx.nativeInput(sid, bytes, size, token, !shown)) return -22;
    const uint64_t inputUs = nowUs();
    rc = owner->tx.transaction();
    if (rc)
      note("V11 native first-input session %08x status %d elapsed-us %llu output-ready %u",
           sid, rc, (unsigned long long)(nowUs() - inputUs), unsigned(owner->tx.rawStarted));
    if (!rc) gSessions.start(sid);
    if (rc) { owner->error = rc; nativeSnapshot(*owner, false); }
  } else {
    rc = owner->tx.streamSubmit(bytes, size, token, !shown);
  }
  return rc;
}
extern "C" int sm8750_video_native_poll(uint32_t sid,native::Frame *frame)
{
  if (!frame || !gCoreLock) return -22;
  CoreHold hold;
  NativeOwner *owner;
  if (const int failed = gSessions.take(gDecoders, sid, owner)) return failed;
  NativeOwner &o = *owner;
  const uint32_t wd = __atomic_load_n(&gIrisIrq.watchdog, __ATOMIC_ACQUIRE);
  if (wd) gBringup.watchdogSeen |= wd;
  if (__atomic_load_n(&gIrisIrq.stormed, __ATOMIC_ACQUIRE) &&
      !__atomic_exchange_n(&gIrisIrq.stormLogged, 1u, __ATOMIC_ACQ_REL)) {
    note("irq: SPI %u stuck (status %08x, count %llu spurious %llu): line disabled until the next session or power-up",
         kIrisSpi, gIrisIrq.stormStatus, (unsigned long long)__atomic_load_n(&gIrisIrq.count, __ATOMIC_RELAXED),
         (unsigned long long)__atomic_load_n(&gIrisIrq.spurious, __ATOMIC_RELAXED));
  }
  // Caller may already hold one output loan during a guest request. Pumping
  // continues without replacing it; other RAW completions remain in the ledger.
  const unsigned delivered = gBringup.router.delivered, dropped = gBringup.router.dropped;
  const int rc=o.tx.pump();
  if (gBringup.router.dropped != dropped) note("V12 HFI messages for no open session dropped %u", gBringup.router.dropped);
  // Messages this pump handed to other sessions: their workers look again.
  if (gBringup.router.delivered != delivered) irisWake();
  if (rc) return rc;
  if (gBringup.mem.uc) {
    const uint32_t h = hfi::qhdr(hfi::kMsgq);
    if (gBringup.mem.ld(h + hfi::kQRead) != gBringup.mem.ld(h + hfi::kQWrite)) irisWake();
  }
  if(frame->hasFrame())return 1;
  session::DecSession<Bringup<KernelHw>>::OutputFrame f;
  if(!o.tx.popOutput(f))return 1;
  if (f.index == ~0u) {
    // EBD+HFI_PROP_NO_OUTPUT without an output RAW loan: record has no image buffer.
    frame->memory = nullptr; frame->cpu = nullptr; frame->length = 0; frame->iova = 0;
    frame->token = f.token; frame->index = ~0u; frame->noOutput = true; frame->zeroCopySlot = -1;
    frame->layout = native::Layout{};
    frame->layout.codec = o.config.format();
    frame->layout.bitdepth = o.config.depth;
    frame->layout.format = o.config.pixelFormat();
    return 0;
  }
  auto *b=o.lease.layout.find(session::Raw,f.index);
  if(!b||b->queued||b->pendingRelease||b->readonly||o.loanActive[f.index])return kErrHfi;
  IOMemoryDescriptor *loan = nullptr;
  if (f.zeroCopySlot < 0) {
    loan=IOSubMemoryDescriptor::withSubRange(gHw.arenaMemory(o.lease.arena),b->off,b->size,kIODirectionInOut);
    if(!loan)return kErrNoMemory;
  }
  o.loans[f.index]=loan;
  o.loanActive[f.index]=true;
  frame->memory=loan;frame->cpu=loan ? (o.lease.layout.cpu+b->off) : nullptr;frame->length=b->size;
  frame->iova=b->iova();frame->token=f.token;frame->index=f.index;frame->zeroCopySlot=f.zeroCopySlot;
  const auto &l=o.lease.layout;const auto &psc=o.tx.psc;
  const uint32_t pixelBytes=o.config.depth==10?2:1;
  frame->layout.width=o.config.s.width;frame->layout.height=o.config.s.height;
  frame->layout.codedWidth=l.geo.width;frame->layout.codedHeight=l.geo.height;
  frame->layout.cropLeft=psc.crop[0]>>16;frame->layout.cropTop=psc.crop[0]&65535;
  frame->layout.stride=l.geo.stride;frame->layout.scanlines=l.geo.scanlines;
  frame->layout.yOffset=frame->layout.cropTop*l.geo.stride+frame->layout.cropLeft*pixelBytes;
  frame->layout.uvOffset=l.uvOffset()+(frame->layout.cropTop/2)*l.geo.stride+frame->layout.cropLeft*pixelBytes;
  frame->layout.bytes=l.rawBytes();frame->layout.codec=o.config.format();frame->layout.bitdepth=o.config.depth;frame->layout.format=o.config.pixelFormat();
  frame->layout.rawCount=o.tx.rawQueueCount();
  frame->noOutput=!f.bytes;
  return 0;
}
struct ZeroCopyPin {
  IOMemoryDescriptor *md = nullptr;
};
static void freeZeroCopyPin(void *h)
{
  auto *pin = static_cast<ZeroCopyPin *>(h);
  if (!pin) return;
  if (pin->md) {
    pin->md->complete();
    pin->md->release();
  }
  delete pin;
}
extern "C" bool sm8750_video_native_layout(uint32_t sid, native::Layout *out)
{
  if (!out || !gCoreLock) return false;
  CoreHold hold;
  NativeOwner *owner = decoder(sid);
  if (!owner || !owner->tx.rawStarted) return false;
  NativeOwner &o = *owner;
  const auto &l = o.lease.layout;
  const auto &psc = o.tx.psc;
  const uint32_t pixelBytes = o.config.depth == 10 ? 2 : 1;
  out->width = o.config.s.width;
  out->height = o.config.s.height;
  out->codedWidth = l.geo.width;
  out->codedHeight = l.geo.height;
  out->cropLeft = psc.crop[0] >> 16;
  out->cropTop = psc.crop[0] & 65535;
  out->stride = l.geo.stride;
  out->scanlines = l.geo.scanlines;
  out->yOffset = out->cropTop * out->stride + out->cropLeft * pixelBytes;
  out->uvOffset = l.uvOffset() + (out->cropTop / 2) * out->stride + out->cropLeft * pixelBytes;
  out->bytes = l.rawBytes();
  out->codec = o.config.format();
  out->bitdepth = o.config.depth;
  out->format = o.config.pixelFormat();
  out->rawCount = o.tx.rawQueueCount();
  return true;
}
// A session whose window the bank's IOVA space cannot hold copies its frames ("slots-full").
extern "C" bool sm8750_video_native_zerocopy_init(uint32_t sid)
{
  if (!gCoreLock) return false;
  CoreHold hold;
  NativeOwner *o;
  if (gSessions.take(gDecoders, sid, o) || !o->tx.rawStarted) return false;
  (void)gBringup.configureExternalBuffers(o->lease, o->lease.layout.rawBytes(), o->tx.rawQueueCount() + stream::Credits);
  return true;
}
extern "C" int sm8750_video_native_zerocopy_bind(uint32_t sid, IOMemoryDescriptor *md, uint64_t offset,
                                                uint32_t bytes, uint32_t *outIova, int *outSlot)
{
  if (!gCoreLock || !md || !bytes || (bytes & 4095u) || (offset & 4095u) || !outIova || !outSlot)
    return -22;
  {
    CoreHold hold;
    NativeOwner *o;
    if (const int failed = gSessions.take(gDecoders, sid, o)) return failed;
    const int hitRc = gBringup.tryExternalBufferHit(o->lease, md, offset, bytes, outIova, outSlot);
    if (hitRc == kOk) return 0;
    if (hitRc != kErrNoMemory) return hitRc;
  }
  if (offset > md->getLength() || bytes > md->getLength() - offset) return -22;
  if (md->prepare() != kIOReturnSuccess) return kErrNoMemory;
  const unsigned pageCount = bytes / 4096u;
  uint64_t *pages = static_cast<uint64_t *>(IOMalloc(uint64_t(pageCount) * sizeof(uint64_t)));
  if (!pages) {
    md->complete();
    return kErrNoMemory;
  }
  bool ok = true;
  for (unsigned i = 0; ok && i < pageCount;) {
    IOByteCount seg = 0;
    const uint64_t pa = md->getPhysicalSegment(offset + 4096ull * i, &seg, kIOMemoryMapperNone);
    if (seg < 4096 || (pa & 4095)) { ok = false; break; }
    unsigned run = uint32_t(seg / 4096);
    if (run > pageCount - i) run = pageCount - i;
    for (unsigned k = 0; k < run; ++k) {
      const uint64_t p = pa + 4096ull * k;
      if (!managedPage(p)) { ok = false; break; }
      pages[i + k] = p;
    }
    i += run;
  }
  ZeroCopyPin *pin = ok ? new ZeroCopyPin{} : nullptr;
  if (!ok || !pin) {
    IOFree(pages, uint64_t(pageCount) * sizeof(uint64_t));
    if (pin) delete pin;
    md->complete();
    return ok ? kErrNoMemory : -22;
  }
  md->retain();
  pin->md = md;
  bool handleOwned = false;
  int rc;
  // Unbind order in core: unmap -> barrier -> per-bank tlbSync -> freeZeroCopyPin (complete+release).
  {
    CoreHold hold;
    NativeOwner *o;
    rc = gSessions.take(gDecoders, sid, o);
    if (!rc)
      rc = gBringup.importExternalBuffer(o->lease, md, offset, bytes, pages, pageCount, pin,
                                         outIova, outSlot, freeZeroCopyPin, &handleOwned);
  }
  IOFree(pages, uint64_t(pageCount) * sizeof(uint64_t));
  if (rc && !handleOwned) {
    md->complete();
    pin->md->release();
    delete pin;
  }
  return rc;
}
extern "C" void sm8750_video_native_zerocopy_release_inflight(uint32_t sid, int slot)
{
  if (!gCoreLock) return;
  CoreHold hold;
  NativeOwner *o = decoder(sid);
  if (o && slot >= 0) (void)gBringup.releaseExternalBufferInFlight(o->lease, slot);
}
extern "C" int sm8750_video_native_raw_free_index(uint32_t sid)
{
  if (!gCoreLock) return -22;
  CoreHold hold;
  NativeOwner *o = decoder(sid);
  return o ? o->tx.findFreeRaw() : -22;
}
extern "C" int sm8750_video_native_raw_requeue(uint32_t sid, uint32_t index, uint32_t extIova, int extSlot)
{
  if (!gCoreLock || index >= stream::Raws) return -22;
  CoreHold hold;
  NativeOwner *o;
  const int failed = gSessions.take(gDecoders, sid, o);
  return failed ? failed : o->tx.requeueRaw(index, extIova, extSlot);
}
extern "C" int sm8750_video_native_frame_release_ext(uint32_t sid, native::Frame *frame,
                                                    uint32_t nextExtIova, int nextSlot, bool requeue)
{
  if (!frame || !gCoreLock) return -22;
  CoreHold hold;
  NativeOwner *owner = decoder(sid);
  if (!owner) return -22;
  NativeOwner &o=*owner;
  if(frame->index==~0u && !frame->memory && frame->noOutput){
    const uint64_t tok=frame->token; *frame=native::Frame{};
    return o.tx.ledger.retire(tok)?0:-22;
  }
  if(!frame->hasFrame()||frame->index>=stream::Raws)return -22;
  if(!o.loanActive[frame->index]||o.loans[frame->index]!=frame->memory)return -22;
  const auto index=frame->index;const auto token=frame->token;const int oldSlot=frame->zeroCopySlot;
  if(o.loans[index]){o.loans[index]->release();o.loans[index]=nullptr;}
  o.loanActive[index]=false;*frame=native::Frame{};
  if(oldSlot>=0 && (!requeue || oldSlot!=nextSlot)) (void)gBringup.releaseExternalBufferInFlight(o.lease, oldSlot);
  return o.tx.releaseOutput(index,token,nextExtIova,nextSlot,requeue);
}
extern "C" int sm8750_video_native_frame_release(uint32_t sid,native::Frame *frame)
{
  return sm8750_video_native_frame_release_ext(sid, frame, 0, -1, true);
}
extern "C" void sm8750_video_native_cancel(uint32_t sid)
{
  if (!gCoreLock) return;
  CoreHold hold;
  if (NativeOwner *o = decoder(sid)) o->tx.cleanup = true;
}

extern "C" int sm8750_video_native_close(uint32_t sid)
{
  if (!gCoreLock) return -45;
  CoreHold hold;
  const int index = gSessions.index(sid);
  NativeOwner *owner = index < 0 ? nullptr : gDecoders[index];
  bool loans=false;
  if(owner)for(unsigned i=0;i<stream::Raws;++i)loans|=(owner->loans[i]!=nullptr||owner->loanActive[i]);
  const int start = gSessions.closing(sid,loans);
  if (start) return start; // never free while worker or descriptor consumer owns it
  auto &core = gBringup;
  int rc = 0;
  if (owner) {
    const int sessionRc = owner->error ? owner->error : owner->tx.r.error;
    rc = coreError();
    if (owner->gone || (!rc && owner->residentCleanReject && !owner->attempted)) {
      rc = 0;   // the firmware does not know the session
    } else if (!rc && owner->attempted && (!sessionRc || owner->tx.sessionRecoverable())) {
      // A stream that the firmware refuses ends only its session: STOP and CLOSE fence the arena (Linux iris_common.c).
      auto &tx = owner->tx;
      tx.ledger.cancel();
      rc = tx.shutdown(true, sessionRc != 0);
      if (!rc && sessionRc && ((tx.openSent && !tx.r.closed) || tx.coreFatal || core.watchdogSeen || core.rep.fsr)) rc = sessionRc;
    } else if (!rc) {
      rc = sessionRc;
    }
    if (rc) {
      nativeSnapshot(*owner,false);
      if (restartCore(rc)) rc = 0;
    }
    // Only after firmware STOP/CLOSE or core power-off/teardown: unmap -> bank tlbSync -> complete/release.
    const bool fwQuiesced = owner->gone || !core.pst.on || !core.fst.loaded ||
                            !owner->tx.rawStarted || owner->tx.r.stopRaw || owner->tx.r.closed;
    if (!core.failure || !core.pst.on) {
      const int zcRc = core.unbindAllExternalBuffers(owner->lease, freeZeroCopyPin, fwQuiesced);
      if (zcRc && !rc) {
        nativeSnapshot(*owner, false);
        if (!restartCore(zcRc)) rc = zcRc;
        else core.unbindAllExternalBuffers(owner->lease, freeZeroCopyPin, true);
      }
    } else {
      owner->lease.extSlots.leaked += owner->lease.extSlots.activeCount();
    }
    gPreviousNative=owner->tx.observation();gPreviousNative.closeRc=rc;
    gPreviousNative.teardownRc=core.teardownRc;gPreviousNative.dmaHeld=core.dmaHeld;
    note("V6 decoder closed session %08x result %d error %d gone %u decoded %u ETB %u EBD %u PSC %u ms %llu",
         sid, rc, sessionRc, unsigned(owner->gone), owner->tx.r.decoded, owner->tx.r.etb, owner->tx.r.ebd, owner->tx.r.psc,
         (unsigned long long)((nowUs() - owner->openedUs) / 1000));
    if (!rc) {
      rc = core.releaseResidentSession(owner->lease);
      if (rc) {
        nativeSnapshot(*owner, false);
        if (restartCore(rc)) rc = core.releaseResidentSession(owner->lease);
      }
    }
    if (!rc) {
      delete owner;
      gDecoders[index] = nullptr;
    } else note("V9c the core did not go off: session %08x status %d keeps its memory",sid,rc);
  } else note("V5 native close session %08x result 0 no-input 1 firmware-open %u DMA 0", sid,unsigned(core.firstHfi));
  gSessions.closed(sid, rc != 0);
  return rc;
}

extern "C" uint32_t sm8750_video_native_event_seq(void)
{
  return __atomic_load_n(&gIrisIrq.eventGen, __ATOMIC_SEQ_CST);
}

extern "C" void sm8750_video_native_wake(void)
{
  irisWake();
}

extern "C" int sm8750_video_native_wait(uint32_t seen, uint64_t deadlineUs)
{
  IrisIrq &q = gIrisIrq;
  if (__atomic_load_n(&q.eventGen, __ATOMIC_SEQ_CST) != seen) return 0;
  if (deadlineUs != UINT64_MAX) {
    const uint64_t nowAbs = mach_absolute_time();
    uint64_t nowNs = 0;
    absolutetime_to_nanoseconds(nowAbs, &nowNs);
    const uint64_t now = nowNs / 1000;
    if (now >= deadlineUs) return 3;
    const uint64_t deltaUs = deadlineUs - now;
    const uint64_t clampedUs = deltaUs > (UINT64_MAX / 1000ull) ? (UINT64_MAX / 1000ull) : deltaUs;
    uint64_t deltaAbs = 0, oneUsAbs = 0;
    nanoseconds_to_absolutetime(clampedUs * 1000ull, &deltaAbs);
    nanoseconds_to_absolutetime(1000ull, &oneUsAbs);
    assert_wait_deadline((event_t)(uintptr_t)&q.eventGen, THREAD_UNINT, nowAbs + deltaAbs + oneUsAbs + 1);
  } else {
    // 60 s bounded wakeup (iris_core.h): avoid untimed sleep if an IRQ is lost.
    assert_wait_timeout((event_t)(uintptr_t)&q.eventGen, THREAD_UNINT, 60000u, kMillisecondScale);
  }
  if (__atomic_load_n(&q.eventGen, __ATOMIC_SEQ_CST) != seen) {
    clear_wait(current_thread(), THREAD_AWAKENED);
    return 0;
  }
  const wait_result_t r = thread_block(THREAD_CONTINUE_NULL);
  return (r == THREAD_AWAKENED || __atomic_load_n(&q.eventGen, __ATOMIC_SEQ_CST) != seen) ? 1 : 2;
}

extern "C" uint64_t sm8750_video_native_deadline_us(uint32_t sid)
{
  if (!gCoreLock) return UINT64_MAX;
  CoreHold hold;
  NativeOwner *o = decoder(sid);
  return o ? o->tx.deadline : UINT64_MAX;
}

extern "C" uint64_t sm8750_video_native_irq_count(void)
{
  return __atomic_load_n(&gIrisIrq.count, __ATOMIC_RELAXED);
}

static int prepareEncoder(uint32_t sid, const session::EncParams *params)
{
  if (!params) return -22;
  session::EncGeometry geom;
  if (!geom.configure(params->width, params->height, params->stage1,
                      params->rateControl == 2 || params->rateControl == 3, params->hevc, params->bitDepth, params->ltrCount))
    return -22;
  CoreHold hold;
  const int index = gSessions.index(sid);
  if (index < 0 || gDecoders[index] || gEncoders[index]) return -22;
  auto *owner = new NativeEncOwner;
  if (!owner) return kErrNoMemory;
  gEncoders[index] = owner;
  auto &d = owner->lease.demand;
  d.mbpf = vload::mbpf(params->width, params->height);
  d.fps = params->fps ? params->fps : vload::kDefaultFps;
  d.stage = params->stage1 ? 1 : 2;
  d.maxInput = geom.raw;   // iris_scale_clocks sizes an encoder's cycles by its raw input frames
  int rc = session::populateEncLayout(owner->lease.layout, geom) ? kOk : kErrNoMemory;
  if (!rc) rc = bringUp(owner->lease, sid);
  owner->residentCleanReject = cleanReject(rc);
  owner->prepared = (rc == 0);
  if (!rc) {
    owner->attempted = true;
    rc = owner->tx.start(sid, *params);
    if (!rc) {
      gSessions.start(sid);
      note("V11 native enc ready session %08x %ux%u layout %u iova %08x sessions %u",
           sid, params->width, params->height, owner->lease.layout.bytes, owner->lease.layout.iovaBase, gBringup.leaseCount());
    }
  }
  if (rc && !owner->residentCleanReject) owner->error = rc;
  return nativeStatus(rc);
}

extern "C" int sm8750_video_native_enc_prepare(uint32_t sid, const session::EncParams *params)
{
  return sm8750_video_native_ready() ? onOwnStack([&] { return prepareEncoder(sid, params); }) : -22;
}

extern "C" int sm8750_video_native_enc_acquire_input(uint32_t sid, uint32_t *index, uint8_t **cpu, uint32_t *capacity)
{
  if (!index || !cpu || !capacity || !gCoreLock) return -22;
  CoreHold hold;
  NativeEncOwner *o;
  const int failed = gSessions.take(gEncoders, sid, o);
  return failed ? failed : o->tx.acquireInput(*index, *cpu, *capacity);
}

extern "C" void sm8750_video_native_enc_abort_input(uint32_t sid, uint32_t index)
{
  if (!gCoreLock) return;
  CoreHold hold;
  if (NativeEncOwner *o = encoder(sid)) o->tx.abortInput(index);
}

extern "C" int sm8750_video_native_enc_submit_input(uint32_t sid, uint32_t index, uint64_t token, const session::EncFrame *frame)
{
  if (!gCoreLock) return -22;
  CoreHold hold;
  NativeEncOwner *o;
  const int failed = gSessions.take(gEncoders, sid, o);
  return failed ? failed : o->tx.submitInput(index, token, *frame);
}

extern "C" int sm8750_video_native_enc_poll(uint32_t sid, native::EncOutput *out)
{
  if (!gCoreLock) return -22;
  CoreHold hold;
  NativeEncOwner *owner;
  if (const int failed = gSessions.take(gEncoders, sid, owner)) return failed;
  auto &o = *owner;
  const uint32_t wd = __atomic_load_n(&gIrisIrq.watchdog, __ATOMIC_ACQUIRE);
  if (wd) gBringup.watchdogSeen |= wd;
  const unsigned delivered = gBringup.router.delivered;
  const int rc = o.tx.pump();
  if (gBringup.router.delivered != delivered) irisWake();
  if (rc) return rc;
  if (!out) return 1;
  session::EncOutput f;
  if (!o.tx.popOutput(f)) return 1;
  const auto *b = o.lease.layout.find(session::Bitstream, f.index);
  if (!b || f.offset > b->capacity || f.bytes > b->capacity - f.offset) return kErrHfi;
  out->cpu = o.lease.layout.cpu + b->off + f.offset;
  out->bytes = f.bytes;
  out->index = f.index;
  out->flags = f.flags;
  out->token = f.token;
  return 0;
}

extern "C" int sm8750_video_native_enc_release_output(uint32_t sid, uint32_t index)
{
  if (!gCoreLock) return -22;
  CoreHold hold;
  NativeEncOwner *o;
  const int failed = gSessions.take(gEncoders, sid, o);
  return failed ? failed : o->tx.releaseOutput(index);
}

extern "C" void sm8750_video_native_enc_cancel(uint32_t sid)
{
  if (!gCoreLock) return;
  CoreHold hold;
  if (NativeEncOwner *o = encoder(sid)) o->tx.cleanup = true;
}

extern "C" int sm8750_video_native_enc_close(uint32_t sid)
{
  if (!gCoreLock) return -45;
  CoreHold hold;
  const int index = gSessions.index(sid);
  NativeEncOwner *owner = index < 0 ? nullptr : gEncoders[index];
  const int start = gSessions.closing(sid, false);
  if (start) return start;
  auto &core = gBringup;
  int rc = 0;
  if (owner) {
    const int sessionRc = owner->error ? owner->error : owner->tx.stats.error;
    rc = coreError();
    if (owner->gone || (!rc && owner->residentCleanReject && !owner->attempted)) {
      rc = 0;
    } else if (!rc && owner->attempted && (!sessionRc || owner->tx.sessionRecoverable())) {
      // A stream that the firmware refuses ends only its session: STOP and CLOSE fence the arena (Linux iris_common.c).
      rc = owner->tx.shutdown(sessionRc != 0);
    } else if (!rc) {
      rc = sessionRc;
    }
    if (rc && restartCore(rc)) rc = 0;
    note("V11 native enc close session %08x result %d error %d gone %u raw %u/%u bs %u/%u stop %u/%u close %u",
         sid, rc, sessionRc, unsigned(owner->gone), owner->tx.stats.rawQueued, owner->tx.stats.rawDone,
         owner->tx.stats.bsQueued, owner->tx.stats.bsDone,
         unsigned(owner->tx.stats.stopRawAck), unsigned(owner->tx.stats.stopBsAck),
         unsigned(owner->tx.stats.closeAck));
    if (!rc) {
      rc = core.releaseResidentSession(owner->lease);
      if (rc && restartCore(rc)) rc = core.releaseResidentSession(owner->lease);
    }
    if (!rc) { delete owner; gEncoders[index] = nullptr; }
  }
  gSessions.closed(sid, rc != 0);
  return rc;
}

extern "C" uint64_t sm8750_video_native_enc_deadline_us(uint32_t sid)
{
  if (!gCoreLock) return UINT64_MAX;
  CoreHold hold;
  NativeEncOwner *o = encoder(sid);
  return o ? o->tx.deadlineUs() : UINT64_MAX;
}

// ------------------------------------------------------------------------------------------------------------ the service
class Sm8750Video : public IOService {
  OSDeclareDefaultStructors(Sm8750Video)

 public:
  IOService *probe(IOService *provider, SInt32 *score) override;
  bool start(IOService *provider) override;
  void stop(IOService *provider) override;
  IOReturn setPowerState(unsigned long state, IOService *device) override;
};

OSDefineMetaClassAndStructors(Sm8750Video, IOService)

IOService *Sm8750Video::probe(IOService *provider, SInt32 *score)
{
  if (!bootArg("sm8750-video", 0) || !OSDynamicCast(IOPlatformExpertDevice, provider)) return nullptr;
  return IOService::probe(provider, score);
}

bool Sm8750Video::start(IOService *provider)
{
  if (!IOService::start(provider)) return false;
  gCoreLock = IOLockAlloc();
  if (!gCoreLock) return false;
  gVideoService = this;
  if (!bootArg("sm8750-video-vt", 0)) {
    note("V11 boot core reservation skipped: sm8750-video-vt=0, no session can open");
  } else {
    if ((gBringup.dmaHeld = gHw.dmaAllocCore(gBringup.dma))) {
      gHw.dmaOwners("core-ready");
      note("V11 boot core-only DMA ready (no session arena allocated at idle)");
    } else {
      note("V11 boot core reservation failed no-decoders 1");
    }
    note("vt attach: sm8750-video-vt=1 result=%d", sm8750_video_vt_attach());
  }
  gPmJoined = (sm8750power::join(this) == kIOReturnSuccess);
  note("sleep: PM tree %s", gPmJoined ? "joined" : "failed");
  return true;
}

void Sm8750Video::stop(IOService *provider)
{
  if (gPmJoined) {
    PMstop();
    gPmJoined = false;
  }
  sm8750_video_vt_release_surface_root();
  IOService::stop(provider);
}

IOReturn Sm8750Video::setPowerState(unsigned long state, IOService *)
{
  IOLockLock(gCoreLock);
  if (state == sm8750power::kOff) {
    gSleep.close();
    int rc = kOk;
    if (gBringup.firstHfi && !gBringup.residentCollapsed && !gBringup.failure) {
      irisIrqDisable(gBringup);
      rc = gBringup.suspendResident(freeZeroCopyPin);
      if (gBringup.failure) (void)restartCore(rc);
      else if (rc != kOk && !gBringup.residentCollapsed && gBringup.domainPowerReady()) irisIrqEnable();
    }
    note("sleep: kOff resident=%u collapsed=%u sessions=%u rc=%d", unsigned(gBringup.firstHfi),
         unsigned(gBringup.residentCollapsed), gBringup.leaseCount(), rc);
  } else {
    if (gBringup.leaseCount() && gBringup.residentCollapsed) {
      const int rc = gBringup.resumeResident();
      if (rc) (void)restartCore(rc);
      else irisIrqEnable();
      note("sleep: kOn active-session resume rc=%d", rc);
    } else {
      note("sleep: kOn lazy collapsed=%u", unsigned(gBringup.residentCollapsed));
    }
    gSleep.open(gCoreLock);
  }
  IOLockUnlock(gCoreLock);
  return sm8750power::kAckNow;
}
