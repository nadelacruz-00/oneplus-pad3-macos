/* SPDX-License-Identifier: MIT */
#ifndef A830_SUSPEND_H
#define A830_SUSPEND_H
#include <stddef.h>
#include <stdint.h>

/* UniXNU-piano (macOS 27, compiled with ADRENO830_MACOS): the GPU's part of a system suspend, sm8750-gpu-suspend=1 (UniXNU-piano
 * docs/drivers/gpu.md "System suspend", docs/power.md §4, package/include/Sm8750PowerContract.h). Four steps, each on the thread
 * the system runs it on, in this order:
 *   1. kOff (setPowerState, the power tree's thread): the submission gate shut, the GPU quiet (no holder, everything retired; a
 *      hang is ended by the hang detection and the recovery, after which the GPU is idle), then A830PowerState's full slumber (PREPARE_SLUMBER, the RSCC
 *      sleep that drops the GMU's own GX, CX and DDR votes through the GPU's RSC, GBIF halt, the CX power-off). The GPU then
 *      stays asleep: no submission, touch, screen or IFPC wake, and no idle vote, until step 4 (A830PowerState::suspend).
 *   2. the platform sleep action (IOCPUSleepKernel's PreSleep, after every driver of the power tree acknowledged its kOff): the
 *      host votes, under the orchestrator's host-vote mutex and the DRV-2 lock (Sm8750RpmhWriteActive): the DDR (SH0, MC0, ACV)
 *      to the keepalive minimum, or to the display's floor while the panel is still scanning out, then CX and MX to railVlvl
 *      (0: hlvl 0, the votes gone; never below the lit panel's NOM_L1 while it scans; never above what is held). These host
 *      votes are the only HLOS votes for CX, MX and the DDR on this system (UFS, the display and the CPU have none of their own),
 *      which is why they wait for PreSleep and why the rails' default is NOM_L1 (A830Idle.h's idle level, what UFS at HS-G5, USB
 *      and the lit panel need) and 0 only on request. CN0 stays (the CPU's config-NoC keepalive; only a SLEEP set drops it).
 *   3. the platform wake action (PostResume, before any driver's kOn): the rails back to what was held, then the DDR.
 *   4. kOn: the votes again if step 3 did not run or failed, the gate open and, with eagerWake, the GPU woken at once (its first
 *      frame then waits for nothing; the wake's time is reported against wakeBoundMs).
 * A failed slumber entry in 1 gives the GPU to the recovery (kOff waits for it to finish) and asks the kernel to cancel this sleep
 * (sm8750power::cancelSystemSleep, k27 0064): the GPU is up, so the system must not report itself asleep. The next sleep tries again.
 * A failure in 2 puts back what went down; in 3 it is tried again in 4.
 * The votes stay ACTIVE-only: what persists through the sleep is these lowered values (no SLEEP/WAKE TCS is written here). */

/* The display's scanout as the power contract reads it (Sm8750PowerContract.h sm8750power::displayScanout). */
enum A830Scanout : uint8_t {A830ScanoutUnknown,A830ScanoutRunning,A830ScanoutStopped};

/* What CX/MX keep while the panel scans out: NOM_L1 (A830Idle.h: the boot framebuffer's MMCX, whose parent domain is CX). */
enum : uint32_t {A830SuspendDisplayRailVlvl=0x140};

struct A830SuspendConfig {
    bool enabled=false;          /* sm8750-gpu-suspend=1 */
    uint32_t railVlvl=0x140;     /* sm8750-gpu-suspend-rails: host CX/MX while suspended (RPMh vlvl); 0: the rails' votes gone */
    uint8_t ddrFloorLevel=5;     /* the display's DDR floor while it scans (sm8750-gpu-idle-ddr's level) */
    bool eagerWake=true;         /* sm8750-gpu-suspend-wake: wake the GPU in kOn (0: the first submission wakes it) */
    uint32_t wakeBoundMs=100;    /* sm8750-gpu-suspend-wake-ms: a wake slower than this is reported as over the bound */
    uint32_t displayWaitMs=300;  /* PreSleep: how long to wait for Sm8750Dpu's panel sleep to finish (it runs on its own thread) */
    uint32_t failTest=0;         /* sm8750-gpu-suspend-fail-test=N: suspend N counts as a failed entry, the GPU untouched (a test) */
};

/* The DDR vote while suspended: 0 kBps (Sm8750RpmhHostDdr's keepalive minimum: SH0/MC0 x = y = 1, ACV off) once the scanout
 * stopped; else the display's floor, never above what is held (a held vote below the floor stays). */
static inline uint32_t A830SuspendDdrKbps(uint32_t heldKbps,uint8_t scanout,uint32_t floorKbps)
{
    if(scanout==A830ScanoutStopped)return 0;
    return floorKbps && floorKbps<heldKbps?floorKbps:heldKbps;
}

/* The rails' RPMh level while suspended: the configured one, but at least the lit panel's while the scanout is not known stopped. */
static inline uint32_t A830SuspendRailVlvl(uint32_t railVlvl,uint8_t scanout)
{
    if(scanout==A830ScanoutStopped)return railVlvl;
    return railVlvl>A830SuspendDisplayRailVlvl?railVlvl:A830SuspendDisplayRailVlvl;
}

/* The hlvl of one ARC (its vlvl table, `count` levels) for `vlvl`: 0 for vlvl 0 (the vote gone), else the first level reaching
 * vlvl, never above the level held; a table without such a level keeps the held one. */
static inline uint32_t A830SuspendRailHlvl(const uint16_t *table,uint8_t count,uint32_t heldHlvl,uint32_t vlvl)
{
    if(!vlvl)return 0;
    for(uint32_t h=0;table && h<count;++h)
        if(table[h]>=vlvl)return h<heldHlvl?h:heldHlvl;
    return heldHlvl;
}

/* Where the suspend is (the board's, one per boot; kOff, PreSleep, PostResume and kOn run one after the other). */
enum A830SuspendPhase : uint8_t {A830SuspendUp,A830SuspendGpuDown,A830SuspendVotesDown};
/* kOff's outcome. */
enum A830SuspendOutcome : uint8_t {
    A830SuspendOk,          /* the GPU is down (full slumber, gate shut) */
    A830SuspendOff,         /* not participating: sm8750-gpu-suspend=0 or the GPU not running */
    A830SuspendFailed,      /* the slumber entry failed: the recovery has the GPU (kOff waits for it); the sleep is cancelled */
    A830SuspendLost,        /* the GPU is lost: nothing of it is touched, its votes stay */
};

struct A830SuspendMachine {
    uint8_t phase=A830SuspendUp;
    uint8_t last=A830SuspendOff; /* the last kOff outcome */
    uint32_t suspends=0,refusals=0,voteDowns=0,voteFailures=0,wakes=0,wakeFailures=0,overBound=0;
    uint32_t lastWakeUs=0,maxWakeUs=0;
    bool sleepWanted() const {return phase==A830SuspendUp;}
    void sleepDone(uint8_t outcome)
    {
        last=outcome;
        if(outcome==A830SuspendOk) {phase=A830SuspendGpuDown;++suspends;return;}
        if(outcome!=A830SuspendOff)++refusals;
    }
    /* A system sleep must not go on with the GPU up after a failed slumber entry (the cancel is k27 0064's). Lost or off: nothing of
     * the GPU is powered by this driver's votes beyond what the loss left; no cancel. */
    static bool cancelWanted(uint8_t outcome) {return outcome==A830SuspendFailed;}
    bool votesDownWanted() const {return phase==A830SuspendGpuDown;}
    void votesDownDone(bool ok) {if(ok) {phase=A830SuspendVotesDown;++voteDowns;} else ++voteFailures;}
    bool votesUpWanted() const {return phase==A830SuspendVotesDown;}
    void votesUpDone(bool ok) {if(ok)phase=A830SuspendGpuDown; else ++voteFailures;}
    /* kOn: the GPU comes back only with its votes back (a GPU powered up on rails that went to 0 is not safe: Sm8750GpuPowerOn
     * needs the host's cx/mx votes held). */
    bool wakeWanted() const {return phase==A830SuspendGpuDown;}
    void wakeDone(bool ok,uint32_t us,uint32_t boundMs)
    {
        phase=A830SuspendUp;
        if(!ok) {++wakeFailures;return;}
        ++wakes;lastWakeUs=us;
        if(us>maxWakeUs)maxWakeUs=us;
        if(boundMs && us>uint64_t(boundMs)*1000u)++overBound;
    }
};

/* What the first CX power-up after a CX power-off found (Adreno830Start opCxPowerOn and opCxLostFound): whether the GPU's CX
 * domain kept its state through the sleep, and where a failed power-up stopped. kept/found are Sm8750GpuPowerReadKept's
 * words after the last power-up and at this wake. */
enum : uint32_t {A830CxKeptWords=7};
/* The clocks a CX GDSC power-up may wait on, as bits: per always-on CBCR i (0x9004, 0x9008, 0x9064, 0x90cc, 0x93a4, 0x93a8) its
 * CLK_OFF (bit 31) and enable (bit 0); gcc_gpu_cfg_ahb_clk's CLK_OFF and enable; GCC's votes for GPU_CC's GPLL0 branches (0x52000
 * bits 15, 16) and GPLL0's LOCK_DET. valid 0: not read. */
struct A830CxClocks {
    uint8_t aonOff,aonEn,ahbOff,ahbEn,gpll0Vote,gpll0DivVote,gpll0Lock;
    bool valid;
};

struct A830CxWakeReading {
    uint32_t kept[A830CxKeptWords],found[A830CxKeptWords];
    uint8_t compared;            /* words compared (0: no reading) */
    uint32_t lost;               /* bit i: word i read otherwise than after the last power-up */
    uint32_t tcmRet;             /* CX_MISC TCM_RET_CNTL after the power-up (UINT32_MAX: not read) */
    bool coldFound;              /* the hardware showed the loss (A830PowerOps::cxLostFound's answer) */
    uint8_t powerStatus,powerStep,powerBlock;  /* a failed Sm8750GpuPowerOn: Sm8750GpuPowerStatus, step, block */
    uint32_t powerOffset,powerValue;           /* and its last register and value */
    /* The CX GDSC's GDSCR, CFG_GDSCR and GDS_HW_CTRL (Sm8750GpuPowerReadGdsc) after the last power-up, after the last power-off,
     * at this wake before the power-up, and where a failed power-up stopped (0 0 0 when it did not fail); and the GPU RSC's
     * RSC_STATUS0_DRV0 at this wake. The previous wake's are those of the last wake that powered up, the comparison for a
     * failed one (a slumber of the GPU alone, with the SoC's CX up). */
    uint32_t gdscUp[3],gdscOff[3],gdscFound[3],gdscFail[3];
    uint32_t rsccFound;
    uint32_t gdscPrevOff[3],gdscPrevFound[3];
    uint32_t rsccPrevFound;
    bool prevValid;
    /* The APPS gfx/gmxc votes this power-up sent before it (Sm8750RpmhHostGx): hlvls, and its Sm8750Rpmh result (0 ok). */
    uint8_t gfxHlvl,gmxcHlvl;
    int16_t gxRpmh;
    bool gxSent;
    /* Sm8750GpuPowerReadDiag after the last power-up and where a failed one stopped: GPU_CC 0x9088/0x908c/0x9090, the CLK_OFF bits
     * (bit 31) of the six always-on CBCRs as bits 0..5, and gcc_gpu_cfg_ahb_clk's CLK_OFF. */
    uint32_t cfgUp[3],cfgFail[3];
    uint8_t aonOffUp,aonOffFail;
    bool ahbOffUp,ahbOffFail;
    /* The clocks at this wake before gxSupply and the power-up, and at the last good wake: A830CxClocks of Sm8750GpuPowerReadDiag. */
    A830CxClocks clocksPre,clocksPrevPre;
};

/* A new wake's reading starts empty but carries the comparison: the last wake that powered up (its power-off and wake words,
 * its RSC status), or, when the last one failed too, the comparison that one carried. */
static inline void A830CxWakeCarry(const A830CxWakeReading &last,A830CxWakeReading *next)
{
    *next=A830CxWakeReading{};
    next->tcmRet=UINT32_MAX;
    const bool good=last.compared && !last.powerStatus;
    if(!good && !last.prevValid)return;
    for(unsigned i=0;i<3;++i) {
        next->gdscPrevOff[i]=good?last.gdscOff[i]:last.gdscPrevOff[i];
        next->gdscPrevFound[i]=good?last.gdscFound[i]:last.gdscPrevFound[i];
    }
    next->rsccPrevFound=good?last.rsccFound:last.rsccPrevFound;
    next->clocksPrevPre=good?last.clocksPre:last.clocksPrevPre;
    next->prevValid=true;
}

/* One step's evidence (the orchestrator fills it; the board prints it). Rails as RPMh vlvl, DDR in kBps. */
struct A830SuspendReport {
    int32_t result;              /* IOReturn of the step */
    int32_t rpmh;                /* Sm8750Rpmh status of a failed vote (0 none) */
    uint8_t powerPhase;          /* A830PowerPhase after the step */
    uint32_t waitedUs,entryUs,wakeUs,votesUs;
    uint32_t warnings;           /* Sm8750GpuPowerOff warnings of the entry (Sm8750GpuOffCxStillOn: another voter kept CX) */
    uint32_t ddrBefore,ddrAfter,cxBefore,cxAfter,mxBefore,mxAfter;
    bool cxCollapsed;            /* the entry's CX power-off completed */
    bool alreadyAsleep;          /* the GPU was in a full slumber already (sm8750-gpu-idle=2) */
    A830CxWakeReading cx;        /* kOn's wake: what its CX power-up found */
};

struct A830RsccSnap;
#ifdef __cplusplus
extern "C" {
#endif
/* The orchestrator's steps (Adreno830Start.cpp; thread context; NotReady before S10 bound the power state). */
int32_t adreno830_suspend_gpu(A830SuspendReport *report);
/* Blocks (thread context) until GPU fence `fence` retires (kIOReturnSuccess), the GPU is lost (kIOReturnNotResponding), mach absolute
 * time deadline_abs passes (kIOReturnTimeout; 0 none) or the fence is not running yet (kIOReturnNotReady). */
IOReturn adreno830_fence_wait(uint32_t fence,uint64_t deadline_abs);
int32_t adreno830_suspend_votes(uint8_t scanout,const A830SuspendConfig *config,A830SuspendReport *report);
int32_t adreno830_resume_votes(A830SuspendReport *report);
int32_t adreno830_resume_gpu(bool wake,A830SuspendReport *report);
/* The host votes as held now (for lines; vlvl and kBps), and whether a suspend's votes are down. */
void adreno830_host_votes(uint32_t *ddrKbps,uint32_t *cxVlvl,uint32_t *mxVlvl,bool *votesDown);
const struct A830RsccSnap *adreno830_last_rscc_snap(void);
#ifdef __cplusplus
}
#endif
#endif
