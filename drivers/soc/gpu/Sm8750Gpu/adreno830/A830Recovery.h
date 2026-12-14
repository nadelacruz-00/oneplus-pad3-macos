/* SPDX-License-Identifier: MIT */
#ifndef A830_RECOVERY_H
#define A830_RECOVERY_H
#include "A830PowerState.h"

/* Hang detection and recovery of the A830 (ARCHITECTURE 4.13.4, IMPLEMENTATION_PLAN M10 and M13 b).
 *
 * Global device loss (hang-class faults only; SMMU page faults never come here, they cost the one connection its FAR
 * belongs to): RBBM_INT_0_STATUS HANG_DETECT or CP_HW_ERROR, the software watchdog (2 s without progress while work is
 * in flight), a GMU fatal (CM3 fault bit 15, WDOG_BITE), a WPTR fenced write dropped 200 times, a failed slumber or
 * wake. Every such report goes to the recovery:
 *   gate (no submission, no new connection) -> RBBM_INT_0_MASK = 0 -> snapshot into the status block -> GBIF halt (Linux a8xx_bus_clear_pending_transactions: GX side,
 *   then client, then arbiter, then release) -> A830Gmu::forceOff -> [CX powered again only if it was off] -> S4/S5
 *   (GMU firmware reload; the CX timer is not re-seeded while CX stayed up; cold boot with OOB and the GX power check)
 *   -> S6 (hw_init + CP_ME_INIT, the ring empty and the memptrs fence at the last submitted seqno) -> S7 resume
 *   (CP_SET_SECURE_MODE 0 only: the ZAP stays resident; GMEM_PROTECT, HWCG, OOB clear) -> fence waiters woken ->
 *   interrupt lines and the storm-guarded ones re-enabled (armcpu_spi_enable) -> gate open, "GPU RUN".
 * The SMMU contexts are not touched while CX stayed up. Only a recovery whose own step fails (the drain of a register holder,
 * the GMU force-off, the GMU or CP restart, the replay) makes the loss permanent: the gate stays closed (newUserClient refuses,
 * every connection is faulted), "GPU LOST" stays. How often the GPU hung is no reason by itself (Linux msm recover_worker has no
 * global limit; it counts faults per submitqueue and wedges the GPU only when the recovery fails, msm_gpu_recovery_failed).
 * In-flight jobs are replayed (Linux msm recover_worker): nobody is faulted at the gate; once the GMU is forced off the plan op
 * names the culprit (a client's cause only: the job the CP stood in), faults its connection alone and
 * gives the fence S6 restarts at (the culprit's job counts as completed); after S7 and the interrupt restore the replay op puts
 * every other job in flight into the ring again, with its own fence, before the gate opens. Innocent clients (WindowServer first)
 * keep their device and their frames.
 *
 * report() may be called from any context, interrupt context included (two atomics and env.wake); the recovery itself
 * runs on the service thread (A830Dcvs owns it) or synchronously through recover() (S8 self-test timeout, tests). */

/* Global registers captured before the reset (GX only when it is powered), plus what A830RecoveryOps::snapshot adds. */
struct A830HangSnapshot {
    uint64_t whenNs;
    uint8_t cause;
    bool cxOn,gxOn;
    uint8_t reserved;
    uint32_t fence,lastSubmitted;
    /* GMU (CX) */
    uint32_t gfxPwrClkStatus,rpmhPowerState,cxBusyStatus,aoStatus,gmu2hostInfo,cm3InitResult,ahbFenceStatus,intUnmasked;
    /* GX */
    uint32_t rbbmStatus,rbbmStatus1,int0Status,cpRptr,cpWptr,cpIntGlobal,cpRlError[2];
    uint64_t ib1Base,ib2Base;
    uint32_t ib1Rem,ib2Rem;
    /* A830RecoveryOps::snapshot: BR and BV pipes, SMMU CB0 and CB2 */
    uint32_t pipeHwFault[2],pipeIntStatus[2],pipeStatus[2],pipeProtect[2];
    uint32_t smmuFsr[2];
    uint64_t smmuFar[2];
    uint64_t detail;
#ifdef ADRENO830_MACOS
    uint32_t ucheClientPf;   /* UniXNU-piano: UCHE_CLIENT_PF bits 6:0, the UCHE client of the last page fault (Linux a8xx_uche_fault_block) */
#endif
};

/* One pipe's IB1 and IB2 (CP_IB1/IB2_BASE and _REM_SIZE through CP_APERTURE_CNTL_HOST): base and the dwords left. A830Recovery::readIbs
 * fills it, for the hang snapshot (BR) and the fault detail (UniXNU-piano, 2026-11-21: BR and BV at the poll that finds a CB0 fault). */
struct A830IbState {uint64_t ib1Base,ib2Base;uint32_t ib1Rem,ib2Rem;};

/* The gate of the ABI shell (NativeAdrenoPublish/UserClient). */
enum A830Gate : uint8_t {A830GateOpen,A830GateRecovering,A830GateLost};

/* Whether a fault is one a client's job can cause, so the hang is charged to the process whose job the CP stood in
 * (native_adreno_recovery_begin, counted only): RBBM HANG_DETECT, CP_HW_ERROR (a protected register or an
 * illegal packet in an IB) and the software watchdog. A GMU fault or watchdog bite, an HFI exchange, the fenced WPTR write,
 * a slumber or wake and the S8 self-test are the driver's own (unlike hangClass, which counts the self-test as a hang). */
static inline bool A830FaultBlamesClient(uint8_t cause)
{
    return cause==A830FaultHang || cause==A830FaultCpHwError || cause==A830FaultWatchdog;
}

struct A830RecoveryOps {
    void *context;
    /* NativeAdrenoSubmit + NativeAdrenoUserClient: every job not retired fails; each owning connection gets faults++.
     * Returns the jobs failed. */
    uint32_t (*failInflight)(void *context);
    /* NativeAdrenoPublish: Open accepts submissions and new connections; Recovering refuses both (and counts a
     * suspend); Lost refuses both for good and faults every connection. cause is the A830FaultCause of the recovery
     * or loss the gate belongs to (the shell charges a hang only for A830FaultBlamesClient causes). */
    void (*gate)(void *context,uint8_t gate,uint8_t cause);
    void (*fenceSignal)(void *context);                               /* A830Fence::signal: wake every waiter */
    void (*irqRestore)(void *context);                                /* A830Irq: armcpu_spi_enable the storm-guarded lines */
    /* A830Cp: read a _PIPE register through CP_APERTURE_CNTL_HOST under the MMIO lock (aperture written back to 0). */
    IOReturn (*readPipe)(void *context,uint8_t pipe,uint32_t reg,uint32_t *value);
    /* A830Cp/A830Smmu: per-pipe CP fault registers, CB0/CB2 FSR/FAR into the snapshot (may be null). */
    void (*snapshot)(void *context,A830HangSnapshot *snapshot);
    /* The replay (both required). plan, once the GPU stopped (after the GMU was forced off, before S4): the jobs the CP passed
     * retire; for a cause a client's job can produce (A830FaultBlamesClient) the job right after the completed fence is the
     * culprit and is skipped (a hang against its name; its connection keeps its context); *restart gets the fence S6 restarts at (the culprit's, else the completed one; the last submitted one when
     * the plan falls back to failing every job). Returns the jobs that will not run again. replay, after S7, the fence signal and the
     * interrupt restore: every other job in flight goes into the ring again in fence order with its own fence; *replayed the jobs
     * resubmitted. An error makes the loss final. */
    uint32_t (*plan)(void *context,uint8_t cause,uint32_t *restart);
    IOReturn (*replay)(void *context,uint32_t *replayed);
    bool (*cxAccessible)(void *context)=nullptr;         /* hardware preflight for CX-aperture access */
};

struct A830RecoveryConfig {
    /* Linux erhai-v1.0.2 msm_gpu.h:240-241, msm_gpu.c:1032-1040, msm_ringbuffer.h:89-94, a8xx_gpu.c:1336:
     * DRM_MSM_HANGCHECK_DEFAULT_PERIOD (500 ms) halved to 250 ms with CP progress probing, 500 ms no-progress limit. */
    uint32_t watchdogPeriodMs=250;  /* progress check period while work is in flight */
    uint32_t watchdogLimitMs=500;   /* no progress for this long = hang */
    uint32_t gbifTimeoutUs=100000;  /* each GBIF halt acknowledgement */
};

struct A830RecoveryStats {
    uint32_t reports,coalesced,recoveries,failures,watchdogHangs,jobsFailed;
    uint32_t lastMs,maxMs;
    uint8_t lastCause,lostCause;
    uint16_t lostStep;
    IOReturn lostResult;
    uint32_t gbifTimeouts;
    /* UniXNU-piano (2026-11-22): recoveries that replayed (the replay ops ran), jobs replayed, gate-to-open time of the last and the
     * longest recovery in microseconds. */
    uint32_t replayRecoveries,jobsReplayed,lastUs,maxUs;
};
/* The step a failed replay is lost at (stage S6, A830Recovery::recoverLocked): after A830WakeStepIrq. */
enum : uint16_t {A830RecoveryStepReplay=0x18};
/* plan cannot reconstruct the innocent fence stream; the stopped GPU goes to final loss. */
constexpr uint32_t A830RecoveryPlanUnavailable=UINT32_MAX;

class A830Recovery {
public:
    IOReturn init(const A830RecoveryConfig &config,const A830PowerIo &io,const A830PowerEnv &env,const A830PowerOps &ops,
                  const A830RecoveryOps &recoveryOps,A830PowerState *power);
    /* Any context: remember the first cause and wake the service thread. Reports during a recovery are coalesced. */
    void report(uint8_t cause,uint64_t detail);
    bool faultPending() const {
        const auto cause=__atomic_load_n(&pendingCause_,__ATOMIC_ACQUIRE);
        return cause!=A830FaultNone && cause!=Publishing;
    }
    bool pending() const {return faultPending();}
    /* Service thread: run the pending recovery, if any. */
    IOReturn runPending();
    /* Synchronous recovery of `cause` (takes the power mutex). */
    IOReturn recover(uint8_t cause,uint64_t detail);
    /* Final loss without a recovery attempt. Takes the power mutex. */
    void declareLost(uint8_t cause,uint64_t detail,IOReturn result);
    /* Service thread, every watchdogPeriodMs while work is in flight (A830Dcvs calls it); returns true on a new hang. */
    bool watchdogTick(uint64_t now);
    static uint16_t reasonOf(uint8_t cause);
    bool lost() const {return __atomic_load_n(&lost_,__ATOMIC_ACQUIRE);}
    bool busy() const {return __atomic_load_n(&running_,__ATOMIC_ACQUIRE);}   /* a recovery is running */
    /* A recovery (not a final loss) is running: the gate op halts the shell without faulting anybody. */
    bool replaying() const {return __atomic_load_n(&replaying_,__ATOMIC_ACQUIRE);}
    const A830HangSnapshot &snapshot() const {return snapshot_;}
    const A830RecoveryStats &stats() const {return stats_;}
    const A830RecoveryConfig &config() const {return config_;}

    /* GBIF halt (4.13.4; KGSL gen8_halt_gbif / Linux a8xx_bus_clear_pending_transactions): returns the acknowledgements
     * that timed out (bit 0 GX, 1 client, 2 arbiter); halts are released in any case. */
    uint32_t haltGbif(bool gx);
    /* Capture the global registers (GX ones only when GFX_PWR_CLK_STATUS says GX is on). */
    void capture(uint8_t cause,uint64_t detail,A830HangSnapshot *out);
    /* A pipe's (A8XX_PIPE_BR, A8XX_PIPE_BV) IB1/IB2 through the readPipe hook; the caller holds GX up (GX registers). A read that
     * fails leaves its field 0; without the hook (before init) everything is 0. Any thread context (readPipe takes the MMIO lock). */
    void readIbs(uint8_t pipe,A830IbState *out) const;

private:
    static constexpr uint8_t Publishing=A830FaultCount;
    IOReturn recoverLocked(uint8_t cause,uint64_t detail);
    bool cxAccessible() const {return power_->cxOn() && (!rops_.cxAccessible || rops_.cxAccessible(rops_.context));}
    void loseLocked(uint8_t cause,uint8_t stage,uint16_t step,IOReturn result);
    uint32_t rd(uint8_t window,uint32_t offset) const {return io_.read32(io_.context,window,offset);}
    void wr(uint8_t window,uint32_t offset,uint32_t value) const {io_.write32(io_.context,window,offset,value);}
    bool pollGpu(uint32_t dword,uint32_t mask,uint32_t timeoutUs);

    A830RecoveryConfig config_{};
    A830PowerIo io_{};
    A830PowerEnv env_{};
    A830PowerOps ops_{};
    A830RecoveryOps rops_{};
    A830PowerState *power_=nullptr;
    A830HangSnapshot snapshot_{};
    A830RecoveryStats stats_{};
    uint8_t pendingCause_=A830FaultNone;
    uint64_t pendingDetail_=0;
    bool lost_=false,running_=false,initialized_=false,replaying_=false;
    /* watchdog */
    uint64_t wdLastProgress_=0;
    uint32_t wdFence_=0,wdRptr_=0,wdIb1Rem_=0,wdProgressRetries_=0;
    uint64_t wdIb1_=0;
    bool wdArmed_=false;
};

extern "C" {
/* Fault entry for the other modules (A830Irq fault_call, A830Gmu gmuWork/aoIrq, NativeAdrenoRing fenced write, the S8
 * self-test): forwards to the recovery of the running device; a no-op before S10. Interrupt-safe. */
void adreno830_recovery_report(uint8_t cause,uint64_t detail);
/* 0 open, 1 recovering, 2 lost (A830Gate): what the ABI shell checks before a submission or a new connection. */
uint8_t adreno830_recovery_gate(void);
/* Handoff to the ABI gate, from report publication until the worker has stopped admission. */
bool adreno830_recovery_report_pending(void);
/* The running device's recovery counters (false before init): machdep.sm8750_gpu_recovery. */
bool adreno830_recovery_stats(A830RecoveryStats *out);
#ifdef ADRENO830_MACOS
/* UniXNU-piano (macOS 27): the hang verdict's snapshot on the console (NativeAdrenoPublish.cpp; a weak no-op in A830Recovery.cpp),
 * called by the orchestrator's snapshot hook once the CP pipe and SMMU registers are in. Thread context (the recovery's). */
void native_adreno_note_hang_snapshot(const A830HangSnapshot *snapshot);
#endif
}

#endif
