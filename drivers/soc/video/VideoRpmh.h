// SPDX-License-Identifier: BSD-2-Clause-Patent
// Origin: https://github.com/lenzhang/UniXNU-xiaomipad8pro commit 3365412ecd7bfe63fd7a7c83e309a25c8bec6119
// The rails (MXC, MMCX) and the video bus (BCM MM1) by RPMh, through the kernel's service.
// Portable (host tests in tests/bringup_host.cpp against a cmd-db image and a model of the votes).
//
// - the votes this driver holds: MXC at svs and MMCX at max(low_svs, the display's floor)
//   while the core is powered; MXC back to 0 at power-off, MMCX never below the floor (the boot framebuffer's display needs NOM_L1
//   and a DRV-2 vote replaces the DRV's earlier one); MM1 on while powered, off after. Only what changes is sent. These
//   needs go through the shared multimedia-vote helper (Sm8750MmVotes.h): the vote is the maximum of every
//   client's need (Sm8750Camera's level 3 is the other client) with the highest floor any client declares; alone, the same commands.
// The Hw adds to VideoOps.h's: bool rpmhWrite(const rpmh::Cmd *, unsigned) (one batch, waited on), and the shared votes' words:
// volatile uint32_t *mmWords(), volatile uint32_t *mmLock().
#pragma once
#include <stdint.h>
#include "CmdDb.h"
#include "Sm8750MmVotes.h"
#include "VideoOps.h"

namespace sm8750video {
namespace rpmh {

struct Cmd {
  uint32_t addr, data;
};

// -------------------------------------------------------------------------------------------------------- the video's votes
struct Resources {
  Sm8750CmdDbArc mxc = {}, mmcx = {};
  uint32_t mm1 = 0;
  int error = Sm8750CmdDbUnreadable;
  const char *missing = nullptr;
};
inline Resources resources(const uint8_t *db)
{
  Resources r;
  Sm8750CmdDbBcm mm1 = {};
  int rc = sm8750_cmd_db_arc(db, kArcMxc, &r.mxc);
  if (rc) r.missing = kArcMxc;
  if (!rc && (rc = sm8750_cmd_db_arc(db, kArcMmcx, &r.mmcx))) r.missing = kArcMmcx;
  if (!rc && (rc = sm8750_cmd_db_bcm(db, kBcmMm1, &mm1))) r.missing = kBcmMm1;
  r.mm1 = mm1.addr;
  if (!rc && (r.mxc.addr == r.mmcx.addr || r.mm1 == r.mxc.addr || r.mm1 == r.mmcx.addr)) {
    rc = Sm8750CmdDbCorrupt;
    r.missing = "distinct addresses";
  }
  r.error = rc;
  return r;
}

// The votes go through the shared multimedia-vote helper (Sm8750MmVotes.h, Sm8750Gpu's words): the video core is
// one client; Sm8750Camera's level 3 is another; the display's floor is the highest MMCX floor any client declares. With Sm8750Video
// alone the commands are exactly those this file sent before the helper (railsUp: MXC svs and MMCX max(low_svs, floor) in one batch,
// only what changes; railsDown: MXC 0, MMCX to the floor, only what changes and only for what was sent; bus: MM1 on/off when it
// changes); with another client the maximum of the needs is voted, so the video core's release never drops the camera's need.
// The Hw adds: volatile uint32_t *mmWords() (sm8750_mm_votes), volatile uint32_t *mmLock() (sm8750_mm_votes_owner).
struct Votes {
  uint32_t floorVlvl = kMmcxDisplayFloor;   // MMCX is never voted or lowered below this
  bool mm1On = false;                       // the video core's own MM1 need
  uint32_t requests = 0, unchanged = 0;
  Sm8750MmVotes mm{};                        // this client's view of the shared votes (its counters persist)
};
static_assert(kLockTag == Sm8750MmTagVideo, "the shared votes' video tag");
static_assert(kBcmMm1On == SM8750_MM_BCM_ON && kBcmMm1Off == SM8750_MM_BCM_OFF, "MM1's command words");

template <class O>
struct MmContext {
  O *ops;
  const Resources *res;
  Votes *v;
  static uint32_t address(void *c, unsigned r)
  {
    const Resources &x = *static_cast<MmContext *>(c)->res;
    return r == SM8750_MM_MXC ? x.mxc.addr : r == SM8750_MM_MMCX ? x.mmcx.addr : r == SM8750_MM_MM1 ? x.mm1 : 0;
  }
  static int arcLevel(void *c, unsigned r, uint32_t vlvl, uint32_t *hlvl)
  {
    const Resources &x = *static_cast<MmContext *>(c)->res;
    if (r != SM8750_MM_MXC && r != SM8750_MM_MMCX) return -3;
    return sm8750_cmd_db_level(r == SM8750_MM_MXC ? &x.mxc : &x.mmcx, vlvl, hlvl);
  }
  static int sendCmds(void *c, const Sm8750MmCmd *cmds, unsigned n)
  {
    MmContext &k = *static_cast<MmContext *>(c);
    Cmd out[SM8750_MM_RESOURCES];
    for (unsigned i = 0; i < n && i < SM8750_MM_RESOURCES; ++i) out[i] = {cmds[i].addr, cmds[i].data};
    ++k.v->requests;
    return k.ops->hw.rpmhWrite(out, n) ? 0 : -1;
  }
  static void sleepMs(void *c, uint32_t ms) { static_cast<MmContext *>(c)->ops->hw.sleepMs(ms); }
  static void report(void *c, uint32_t event, uint32_t a, uint32_t b)
  {
    if (event == Sm8750MmLockWaiting || event == Sm8750MmLockBusy || event == Sm8750MmLockLost)
      static_cast<MmContext *>(c)->ops->hw.note("rpmh: the shared multimedia-vote lock %s %#x%s", event == Sm8750MmLockWaiting ? "is held by"
                                                : event == Sm8750MmLockBusy ? "stayed held by" : "was lost to", a,
                                                event == Sm8750MmLockBusy ? ": nothing voted" : "");
    (void)b;
  }
};
// One update of the video client's needs (mask: the resources it changes). 0 or kErrRpmh.
template <class O>
int mmUpdate(O &ops, const Resources &res, Votes &v, uint32_t mask, const uint32_t need[SM8750_MM_RESOURCES])
{
  MmContext<O> ctx{&ops, &res, &v};
  const Sm8750MmVotesOps mmOps = {&ctx, MmContext<O>::address, MmContext<O>::arcLevel, MmContext<O>::sendCmds, MmContext<O>::sleepMs,
                                 MmContext<O>::report};
  v.mm.words = ops.hw.mmWords();
  v.mm.lock = ops.hw.mmLock();
  v.mm.tag = Sm8750MmTagVideo;
  v.mm.client = SM8750_MM_VIDEO;
  v.mm.floor[SM8750_MM_MMCX] = v.floorVlvl;
  v.mm.ops = &mmOps;
  const int rc = sm8750_mm_votes_update(&v.mm, mask, need);
  v.mm.ops = nullptr;
  if (!rc && !v.mm.count) ++v.unchanged;
  return rc ? kErrRpmh : kOk;
}

// The rails for a powered core: MXC to mxcVlvl, MMCX to max(mmcxVlvl, floor), in one batch, only what changes. 0 or kErrRpmh.
template <class O>
int railsLevel(O &ops, const Resources &res, Votes &v, uint32_t mxcVlvl, uint32_t mmcxVlvl)
{
  if (res.error) return kErrRpmh;
  const uint32_t need[SM8750_MM_RESOURCES] = {mxcVlvl, mmcxVlvl, 0};
  const int rc = mmUpdate(ops, res, v, 1u << SM8750_MM_MXC | 1u << SM8750_MM_MMCX, need);
  const Sm8750MmVotes &m = v.mm;
  if (rc)
    ops.hw.note("rpmh: rails opp: mxc.lvl hlvl %u (vlvl %#x), mmcx.lvl hlvl %u (vlvl %#x, floor %#x; others mxc %#x mmcx %#x): %u "
                "command(s) FAILED",
                m.level[SM8750_MM_MXC], m.vote[SM8750_MM_MXC], m.level[SM8750_MM_MMCX], m.vote[SM8750_MM_MMCX], v.floorVlvl,
                m.others[SM8750_MM_MXC], m.others[SM8750_MM_MMCX], m.count);
  return rc;
}
// The rails for a powered core: MXC to svs, MMCX to max(low_svs, floor), in one batch, only what changes. 0 or kErrRpmh.
template <class O>
int railsUp(O &ops, const Resources &res, Votes &v)
{
  if (res.error) return kErrRpmh;
  const uint32_t need[SM8750_MM_RESOURCES] = {kMxcNeed, kMmcxNeed, 0};
  const int rc = mmUpdate(ops, res, v, 1u << SM8750_MM_MXC | 1u << SM8750_MM_MMCX, need);
  const Sm8750MmVotes &m = v.mm;
  if (rc)
    ops.hw.note("rpmh: rails up: mxc.lvl hlvl %u (vlvl %#x), mmcx.lvl hlvl %u (vlvl %#x, floor %#x; others mxc %#x mmcx %#x): %u "
                "command(s) FAILED",
                m.level[SM8750_MM_MXC], m.vote[SM8750_MM_MXC], m.level[SM8750_MM_MMCX], m.vote[SM8750_MM_MMCX], v.floorVlvl,
                m.others[SM8750_MM_MXC], m.others[SM8750_MM_MMCX], m.count);
  return rc;
}
// After the power-off: MXC to hlvl 0, MMCX to the floor (nothing when it already is there: the usual case). Only what changes; with
// another client's need (the camera's), its level instead.
template <class O>
int railsDown(O &ops, const Resources &res, Votes &v)
{
  if (res.error) return kErrRpmh;
  const uint32_t need[SM8750_MM_RESOURCES] = {0, 0, 0};
  const int rc = mmUpdate(ops, res, v, 1u << SM8750_MM_MXC | 1u << SM8750_MM_MMCX, need);
  const Sm8750MmVotes &m = v.mm;
  if (rc)
    ops.hw.note("rpmh: rails down: mxc.lvl hlvl %u (others %#x), mmcx.lvl hlvl %u (vlvl %#x): %u command(s) FAILED",
                m.level[SM8750_MM_MXC], m.others[SM8750_MM_MXC], m.level[SM8750_MM_MMCX], m.vote[SM8750_MM_MMCX], m.count);
  return rc;
}
// BCM MM1 on (x 0, y 1, commit) or off (commit, valid 0); waited on. Off is sent only when no other client needs it.
template <class O>
int bus(O &ops, const Resources &res, Votes &v, bool on)
{
  if (res.error) return kErrRpmh;
  const uint32_t need[SM8750_MM_RESOURCES] = {0, 0, on ? kBcmMm1On : 0u};
  const int rc = mmUpdate(ops, res, v, 1u << SM8750_MM_MM1, need);
  const Sm8750MmVotes &m = v.mm;
  if (rc)
    ops.hw.note("rpmh: MM1 %s (%08x) FAILED", on ? "on" : "off", m.level[SM8750_MM_MM1]);
  else if (!on && m.others[SM8750_MM_MM1])
    ops.hw.note("rpmh: MM1 stays on (another client needs it)");
  if (!rc) v.mm1On = on;
  return rc;
}

}  // namespace rpmh
}  // namespace sm8750video
