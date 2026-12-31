/* SPDX-License-Identifier: MIT */
#ifndef SM8750_RPMH_H
#define SM8750_RPMH_H
#include <stdint.h>
#include "CmdDb.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Host side of RPMh for the SM8750 (A830) GPU driver, ARCHITECTURE 4.1.1 and 4.3:
 *  - the GPU's resources out of the AOP command DB (CmdDb.h);
 *  - ARC level selection and BCM vote encoding;
 *  - ACTIVE votes through the kernel's RPMh transport (Sm8750RpmhVote.h);
 *  - the votes this driver holds itself on apps DRV-2 (mx/cx, CN0, DDR), with HLOS semantics,
 *    never revoked (4.2.3 D5, 4.3.3).
 * Two BCM encoders exist on purpose and must not be mixed (4.3.2): the GMU bandwidth table
 * (HFI M2, voted by the GMU through the GPU RSC; Linux a8xx: valid 0 at 0 kBps, ACV BIT(2)) and
 * the host votes (Linux HLOS interconnect: SH0/MC0/CN0 keepalive, never valid 0; ACV BIT(0)).
 * Formats follow Linux drivers/soc/qcom/rpmh-rsc.c, include/soc/qcom/tcs.h,
 * interconnect/qcom/bcm-voter.c, sm8750.c and KGSL adreno_rpmh.c. No allocation and no logging. Only the ACTIVE set is ever
 * written; sleep/wake TCSes are never touched. */

/* Same shape and meaning as struct peripheral_io of SOC kits/Sm8750Platform/PeripheralIO.h:
 * 32-bit access at a byte offset inside one mapped window (Device-nGnRE), and a delay. A
 * distinct name keeps this header includable next to the kit headers. */
typedef struct Sm8750RpmhIo {
    void *context;
    uint32_t (*read)(void *context, uint32_t offset);
    void (*write)(void *context, uint32_t offset, uint32_t value);
    void (*delay)(void *context, unsigned microseconds);
} Sm8750RpmhIo;

/* Return codes: 0, a negative errno value, the same numbers the SoC kit uses, or CmdDb.h's. */
enum {
    Sm8750RpmhOk = 0,
    Sm8750RpmhIoError = -5,         /* a TCS register did not read back what was written */
    Sm8750RpmhBusy = -16,           /* no idle ACTIVE TCS, or the DRV-2 lock was not free within 2 s */
    Sm8750RpmhArgument = -22,
    Sm8750RpmhTimeout = -110,       /* TCS not complete after 2000 x 1 ms; that TCS is retained */
};

enum {
    Sm8750RpmhMaxCommands = 16,

    Sm8750RpmhLockOwnerGpu = 0x41383330,    /* 'A830' */

    /* votes, ARCHITECTURE 4.3.2-4.3.3 */
    Sm8750RpmhRetention = 0x10,             /* RPMH_REGULATOR_LEVEL_RETENTION: never an enable level (Linux rpmhpd.c) */
    Sm8750RpmhLowSvs = 0x40,                /* RPMH_REGULATOR_LEVEL_LOW_SVS: cx/mx with pagani-gpu-rails=0 */
    Sm8750RpmhCn0On = 0x60000001,           /* host CN0 (x 0, y enable_mask); GMU CNOC table level 1 */
    Sm8750RpmhCn0Off = 0x40000000,          /* GMU CNOC table level 0 only: never a host vote */
    Sm8750RpmhSh0BusWidth = 16,             /* Linux a8xx_catalog.c A830 bcms */
    Sm8750RpmhMc0BusWidth = 4,
    Sm8750RpmhDdrChannels = 4,              /* Linux sm8750.c qns_llcc and ebi */
    Sm8750RpmhAcvGpuPerfmode = 1 << 2,      /* GMU bandwidth table only */
    Sm8750RpmhAcvPerfmodeKbps = 10687500,   /* GMU table: DDR level 7 and above */
    Sm8750RpmhAcvHlosEnable = 1 << 0,       /* host ACV: Linux sm8750.c bcm_acv.enable_mask */
    Sm8750RpmhBcmVoteMask = 0x3fff,
    Sm8750RpmhDdrDefaultLevel = 11,         /* pagani-gpu-ddr default (author's measured vote); floor = same */
};

enum {
    Sm8750RpmhResNone, Sm8750RpmhResGfx, Sm8750RpmhResMx, Sm8750RpmhResCx, Sm8750RpmhResGmxc,
    Sm8750RpmhResGbx, Sm8750RpmhResSh0, Sm8750RpmhResMc0, Sm8750RpmhResAcv, Sm8750RpmhResCn0,
};

/* Everything S0 needs from cmd-db. gfx/mx/cx and SH0/MC0/ACV/CN0 are required; gmxc and gbx are optional
 * (count 0), and a dummy gmxc counts as absent (KGSL build_dcvs_table). */
typedef struct Sm8750RpmhResources {
    Sm8750CmdDbArc gfx, mx, cx, gmxc, gbx;
    Sm8750CmdDbBcm sh0, mc0, acv, cn0;
    uint32_t failed;                        /* Sm8750RpmhRes* of the first resource that failed */
} Sm8750RpmhResources;

typedef struct Sm8750RpmhCmd {
    uint32_t addr, data;
} Sm8750RpmhCmd;

typedef struct Sm8750RpmhRequest {
    Sm8750RpmhCmd cmd[Sm8750RpmhMaxCommands];
    uint32_t count;
    uint32_t wait_mask;                     /* WAIT_FOR_CMPL: all commands, or the BCM commit bits */
} Sm8750RpmhRequest;

typedef enum {
    Sm8750RpmhStepNone,
    Sm8750RpmhStepProgram,
    Sm8750RpmhStepDone,
} Sm8750RpmhStep;

/* Evidence of one TCS transaction for the status block ("TCS <slot> st<status> c<cmd0> ..."). */
typedef struct Sm8750RpmhResult {
    uint32_t tcs;                           /* ACTIVE TCS used, 0xffffffff when none was claimed */
    uint32_t status;                        /* last TCS STATUS read (1 = idle) */
    uint32_t command[Sm8750RpmhMaxCommands];/* CMD_STATUS per command at the last poll */
    uint32_t step;                          /* Sm8750RpmhStep reached, or where it failed */
} Sm8750RpmhResult;

/* Look up every resource of Sm8750RpmhResources. SH0, MC0 and ACV need their aux data, and SH0/MC0 a width
 * (their votes scale by the width and divide by the unit). CN0 needs only its entry: the host vote and the
 * GMU CNOC rows are constants. The resources found must have distinct addresses. On failure `out` keeps what
 * was found and `failed` names the resource (for a repeated address, the later one). */
int Sm8750RpmhResourcesParse(const uint8_t *db, Sm8750RpmhResources *out);

/* --- levels and encoding ------------------------------------------------------------------ */

/* The lowest level an ARC is enabled at: the first hlvl whose vlvl is neither 0 nor RETENTION (16). Linux rpmhpd.c
 * rpmhpd_update_level_mapping's enable_corner, the level a power domain gets when it is powered on without a performance
 * state; NoLevel when the table has none. */
int Sm8750RpmhArcEnableLevel(const Sm8750CmdDbArc *arc, uint32_t *hlvl);
/* hlvl of the highest vlvl (pagani-gpu-rails=1, the default). */
int Sm8750RpmhArcTop(const Sm8750CmdDbArc *arc, uint32_t *hlvl);

/* BCM_TCS_CMD: commit<<30 | valid<<29 | (x & 0x3fff)<<14 | (y & 0x3fff). */
uint32_t Sm8750BcmCommand(int commit, int valid, uint32_t x, uint32_t y);

/* {mx, cx} when raising, {cx, mx} when lowering; waits on both. */
int Sm8750RpmhRailRequest(const Sm8750RpmhResources *res, uint32_t mx_hlvl, uint32_t cx_hlvl, int raise,
    Sm8750RpmhRequest *out);

/* Both DDR encoders return {SH0, MC0, ACV} with commit on the last BCM and wherever the next BCM
 * has another VCD, and wait_mask = the commit bits. SH0/MC0 as Linux bcm-voter.c bcm_aggregate: x from the
 * average over all channels, y from the peak of each, kbps*width/buswidth*1000/unit (buswidth 16 and 4),
 * clamped to 0x3fff. */

/* GMU bandwidth table row (A830Votes, HFI BW_VOTE_TBL; never sent from apps DRV-2), x = y: 0 kBps gives
 * valid 0 for all three; ACV y = BIT(2) from 10687500 kBps, else 0. */
int Sm8750RpmhGmuBwRequest(const Sm8750RpmhResources *res, uint32_t kbps, Sm8750RpmhRequest *out);
/* Host DDR vote (apps DRV-2, HLOS identity): SH0/MC0 are keepalive, so 0 kBps still votes
 * x = y = 1 and never valid 0; ACV y = BIT(0) for any bandwidth, valid 0 only at 0 kBps. */
int Sm8750RpmhHostDdrRequest(const Sm8750RpmhResources *res, uint32_t average_kbps, uint32_t peak_kbps, Sm8750RpmhRequest *out);
/* Host CN0 vote: always 0x60000001 (keepalive; 0x40000000 belongs to the GMU CNOC table). */
int Sm8750RpmhHostCn0Request(const Sm8750RpmhResources *res, Sm8750RpmhRequest *out);

/* --- apps RSC DRV-2 ----------------------------------------------------------------------- */

/* `n` commands to the ACTIVE set in one TCS through sm8750_rpmh_write_batch(), waiting for those in wait_mask. Thread context
 * only. Commands are checked first: 4-byte aligned address of slave 3, 4 or 5; ARC data <= 0xff, VRM data < 0x2000, BCM data
 * with bits 31 and 28 clear. */
int Sm8750RpmhWriteActive(const Sm8750RpmhIo *drv2, const Sm8750RpmhCmd *cmds, unsigned n,
    uint32_t wait_mask, Sm8750RpmhResult *result);
int Sm8750RpmhSend(const Sm8750RpmhIo *drv2, const Sm8750RpmhRequest *request, Sm8750RpmhResult *result);

/* --- votes held by this driver (ARCHITECTURE 4.3.3), all ACTIVE ---------------------------- */

/* Defaults are the author's measured votes: rails at the table top, CN0 0x60000001, DDR level 11
 * with ACV BIT(0), floor = boot level. Nothing is ever revoked: apps DRV-2 holds one vote per
 * resource, everybody else's need is in them, and boot-time votes cannot be read back
 * (4.2.3 D5, 4.3.3). Every call sends nothing when the same vote is already held, so the S5
 * floor equal to the boot level costs no TCS. A failed send leaves `held` and the recorded
 * levels as they were. */
enum { Sm8750RpmhHeldRails = 1, Sm8750RpmhHeldCn0 = 2, Sm8750RpmhHeldDdr = 4 };

/* One owner at a time (the start sequence, later the DCVS thread); the DRV-2 lock serializes the
 * hardware, not this structure. `drv2` and `res` must outlive the host. */
typedef struct Sm8750RpmhHost {
    const Sm8750RpmhIo *drv2;
    const Sm8750RpmhResources *res;
    uint32_t held;                          /* Sm8750RpmhHeld* voted by us */
    uint32_t mx_hlvl, cx_hlvl;              /* while Sm8750RpmhHeldRails */
    uint32_t ddr_average, ddr_peak;         /* while Sm8750RpmhHeldDdr (0, 0 = keepalive minimum) */
    /* Sm8750RpmhHostGx's votes, apart from `held`: they are sent from the power transitions, which do not take the host-vote
     * mutex the other votes' callers share, so they never read-modify-write `held`. */
    uint32_t gx_on, gfx_hlvl, gmxc_hlvl;    /* gmxc 0 when cmd-db has none */
    uint32_t sent;                          /* TCS transactions attempted */
    uint32_t failures;                      /* attempted host writes that did not complete/read back */
    Sm8750RpmhRequest request;              /* last request sent */
    Sm8750RpmhResult last;                  /* its TCS evidence */
} Sm8750RpmhHost;

void Sm8750RpmhHostInit(Sm8750RpmhHost *host, const Sm8750RpmhIo *drv2, const Sm8750RpmhResources *res);
/* S1: mx/cx at the top of their tables (`highest`, pagani-gpu-rails=1) or at LOW_SVS (0); mx
 * first when raising, cx first when lowering. */
int Sm8750RpmhHostRails(Sm8750RpmhHost *host, int highest);
/* S2, after GPU_INIT_REGS: CN0 0x60000001, once. */
int Sm8750RpmhHostCn0(Sm8750RpmhHost *host);
/* S2: DDR boot level (pagani-gpu-ddr, kBps of DT level 11 by default, a peak); S5: the floor
 * (pagani-gpu-ddr-floor, = boot level by default, so nothing is sent; 0 = keepalive minimum). From S10 on
 * Sm8750BandwidthVotes votes the DDR, through a host of its own. */
int Sm8750RpmhHostDdr(Sm8750RpmhHost *host, uint32_t average_kbps, uint32_t peak_kbps);
/* The GPU CX GDSC's other supplies, gfx.lvl and gmxc.lvl, at their enable levels (on) or 0 (off), in one TCS that waits on
 * both. Linux powers the CX GDSC inside a power-domain hierarchy whose gxclkctl consumer takes GFX and GMXC (sm8750.dtsi
 * gxclkctl: power-domains GFX, GMXC, GPU_CC_CX_GDSC), so APPS votes both at their enable levels before the GDSC comes up
 * (rpmh trace: gfx.lvl 1, gmxc.lvl 2 at resume) and takes them back with it. Sends nothing when the state is already held; a
 * failed send leaves `held` as it was. */
int Sm8750RpmhHostGx(Sm8750RpmhHost *host, int on);
/* The rails lowered (A830Idle.h). Each at the first level of its table whose vlvl reaches the one given, but never above the level
 * held (this only lowers: cx first, then mx, waits on both, one TCS, the DRV-2 lock as for every vote); Sm8750RpmhHostRails puts them
 * back. Sends nothing while the rails are not held or when nothing changes; a table without such a level keeps that rail. A failed
 * send leaves the held levels as they were. */
int Sm8750RpmhHostRailsIdle(Sm8750RpmhHost *host, uint32_t mx_vlvl, uint32_t cx_vlvl);
/* UniXNU-piano (A830Suspend.h, sm8750-gpu-suspend=1): the rails at exactly these levels (each below its table's usable count;
 * hlvl 0 is the vote gone): {mx, cx} when either goes up, {cx, mx} when both go down, one TCS waiting on both, the DRV-2 lock as
 * for every vote. The system suspend lowers them with it and puts back the levels it found. Sends nothing while the rails are not
 * held or when nothing changes; a failed send leaves the held levels as they were; a level past its table is Argument. */
int Sm8750RpmhHostRailsSet(Sm8750RpmhHost *host, uint32_t mx_hlvl, uint32_t cx_hlvl);

#ifdef __cplusplus
}
#endif
#endif
