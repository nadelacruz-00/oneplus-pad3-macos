/* SPDX-License-Identifier: MIT */
#ifndef ADRENO830_STATUS_H
#define ADRENO830_STATUS_H
#include <IOKit/IOTypes.h>
#include <stddef.h>
#include <stdint.h>

/* The A830 status block (ARCHITECTURE 8.2): a fixed-layout global the driver only stores into. Nothing here logs or
 * formats on a hot path: the stages write fields, adreno830_status_publish() lays the overlay rows out when a stage
 * starts, ends, stops or fails (and the DCVS thread once a second), and hands them to the boot overlay (BootProgress)
 * and the registry property only when their text changed. */
enum A830Stage : uint8_t {A830SInputs,A830SPower,A830SSecureCx,A830SSmmu,A830SFirmware,A830SGmu,
                          A830SCp,A830SZap,A830SFence,A830SMetal,A830SDcvs,A830StageCount,A830SRunning=15};
enum A830State : uint8_t {A830Idle,A830Busy,A830Done,A830Failed,A830Stopped,A830Lost,A830Recovering,A830Slumber};
/* Reason codes (ARCHITECTURE 8.3), shown as r<n>. */
enum A830Reason : uint16_t {
    A830ReasonNone,A830ReasonArgument,A830ReasonFirmware,A830ReasonSocInfo,A830ReasonCmdDb,A830ReasonTimeout,
    A830ReasonUnexpectedState,A830ReasonReadback,A830ReasonSmc,A830ReasonRpmh,A830ReasonSmmuRoute,A830ReasonSmmuFault,
    A830ReasonNoMemory,A830ReasonGmuNmi,A830ReasonGmuFault,A830ReasonHfiStatus,A830ReasonF2hError,A830ReasonCpFault,
    A830ReasonHang,A830ReasonIrqWiring,A830ReasonPublish,A830ReasonStopped,
    A830ReasonGmuHostResource,   /* 22: the GMU asked for a host resource (F2H MEM_ALLOC / CNTR_REGISTER), unsupported in RB mode */
    A830ReasonIrqStorm,          /* 23: an interrupt was turned off by the storm guard (run-time event, see irq_off) */
    A830ReasonUnsupported,       /* 24: a boot argument asks for what this build does not have (pagani-gpu-hwsched=1) */
    A830ReasonCount
};
enum : uint32_t {Adreno830StatusMagic=0x41383330 /* 'A830' */,Adreno830StatusVersion=1};
enum : unsigned {Adreno830StatusRows=4,Adreno830StatusRowBytes=68,Adreno830StatusRowMax=66};   /* 1216 px / 18 px = 67 cells */
/* irq_off bits (8.2) and sticky[] indices. */
enum : uint32_t {
    A830IrqOffGpu=1u<<0,A830IrqOffHfi=1u<<1,A830IrqOffGmu=1u<<2,A830IrqOffSmmuCb0=1u<<3,A830IrqOffSmmuCb2=1u<<4,
    A830IrqOffCxHost=1u<<5,A830IrqOffScmWaitq=1u<<6,
};
enum : unsigned {A830StickySmmuGfsr,A830StickyCb0Fsr,A830StickyCb2Fsr,A830StickyGmuAo};
/* qmp (8.2). */
enum : uint8_t {A830QmpNotRun,A830QmpDone,A830QmpTimeout,A830QmpRefused};

/* ---- Diagnostic pages (rows 1-3 with pagani-gpu-status=2): the aux words of each stage (8.4). ----
 * A stage writes its own words; adreno830_status_begin() clears aux when the next stage shows another page. Values
 * that are not known yet print as "-" where a valid bit exists. */
/* S0 page. aux[0]: the valid bits below. aux[1]: ARC level counts, one byte each: gfx, mx, cx, gmxc (0xff = absent in
 * cmd-db). aux[2], aux[3]: BCM SH0 and MC0 as unit | width << 32. aux[4]: ACV vcd | CN0 vcd << 8. */
enum : uint64_t {
    A830S0SocId=1u<<0,A830S0FeatureCode=1u<<1,A830S0SpeedBin=1u<<2,
    A830S0FirmwareChecked=1u<<3,A830S0FirmwareOk=1u<<4,A830S0Arc=1u<<5,A830S0Bcm=1u<<6,
};
/* S1/S2 page ("PWR", "SCM", "TCS"):
 *   aux[0] Sm8750GpuPowerTrace step | block << 8 | offset << 32      aux[1] its value | GPU_CC_PLL0 MODE << 32
 *   aux[2] GPU_INIT_REGS x0 (64 bits)                                 aux[3] its x1 (low 32) | SMC instructions << 32
 *   aux[4] SW_FUSE_VALUE | SW_FUSE_FREQ_LIMIT_STATUS << 32
 *   aux[5] the last TCS transaction: A830StatusTcs() packing
 *   valid bits in the top byte of aux[5] say which of the three groups was recorded (A830S1Power, A830S1Scm, A830S1Tcs). */
enum : uint64_t {A830S1Power=1ull<<61,A830S1Scm=1ull<<62,A830S1Tcs=1ull<<63};
static inline uint64_t A830StatusTcs(uint32_t slot,uint32_t status,uint32_t cmd0,uint32_t cmd1,uint32_t cmd2)
{
    return (uint64_t)(slot&0xf)|(uint64_t)(status&0xf)<<4|(uint64_t)(cmd0&0x1ffff)<<8|(uint64_t)(cmd1&0x1ffff)<<25|
           (uint64_t)(cmd2&0x1ffff)<<42;
}
/* S3 page ("SMMU ID", "ACR", "CB0"): aux[0] IDR0 | IDR1 << 32, aux[1] IDR2 | sCR0 << 32, aux[2] sACR | sGFSR << 32,
 * aux[3] S2CR of the GPU slot | (slots gpu | lpac << 8 | gmu << 16) << 32 | the CP_SMMU_APERTURE outcome (A830StatusAperture,
 * bits 56-58) (A830Smmu::fillStatus), aux[4] CB0 SCTLR | ACTLR << 32, aux[5] CB2 SCTLR | ACTLR << 32. The FSRs shown are
 * sticky[A830StickyCb0Fsr/Cb2Fsr], the faults smmu_faults. The ACR row ends with " AP<state>" once fillStatus recorded the
 * aperture (0 not run yet, 1 granted, 2 refused: A830Smmu::apertureState, M14 P0). */
enum : unsigned {A830StatusApertureShift=56};
static inline uint64_t A830StatusAperture(uint32_t state)
{
    return (uint64_t(state<3?state:3)|4u)<<A830StatusApertureShift;   /* bit 58: recorded */
}
/* S4 page ("CXT", "GMU", "SQE"): aux[0] the CX always-on counter written, aux[1] the measured skew in ticks,
 * aux[2] GMU blocks | DDR bytes << 32, aux[3] SQE bytes | AQE bytes << 32, aux[4] TCM bytes. */
/* S5 page ("GMU FW", "HFI", "OOB"): aux[0] core version | HFI version << 32, aux[1] CM3_FW_INIT_RESULT | init ms (16 bits,
 * saturating) << 32, aux[2] HFI status M1 | M2 << 16 | M6 << 32 | M8 << 48,
 * aux[3] M9 | M5 << 16 | OOB ack us << 32, aux[4] GFX_PWR_CLK_STATUS | RPMH_POWER_STATE << 32,
 * aux[5] GMU2HOST_INTR_INFO << 32. The AO status shown is sticky[A830StickyGmuAo].
 * HFI statuses are 16 bits; A830HfiNotSent marks a message not sent (or not answered). */
enum : uint16_t {A830HfiNotSent=0xffff};
/* S6/S7 page ("CP", "SQE", "ZAP"): aux[0] CP_RB_RPTR | CP_RB_WPTR << 32, aux[1] RBBM_STATUS | CP_HW_FAULT << 32,
 * aux[2] SQE PC BR | BV << 32, aux[3] CP_PROTECT_STATUS | GMU_RBBM_INT_UNMASKED_STATUS << 32 (A830Cp::dumpStall),
 * aux[4] ZAP x0 of the deciding SMC (64 bits), aux[5] its x1[31:0] | step << 32 | WAITQ sleeps (<= 255) << 40 |
 * SMC instructions (<= 0xffff) << 48 (A830Zap::noteStatus). */
/* S8 page ("IRQ 332", "COH", "TS"): aux[0] GIC readback | wake us << 32, aux[1] 332 count, aux[2] coherence results
 * (2 bits each: V4, V9a, V9b, V9c from bit 0; A830Coh*), aux[3] CP always-on counter, aux[4] GMU AO counter,
 * aux[5] scratch readback | self-test fence << 32. */
enum : uint8_t {A830CohNotRun,A830CohPass,A830CohFail};
/* S9 page: generic layout. */
/* S10 and run page ("DCVS", "MEM", "IRQ"): aux[0] DCVS min MHz | max MHz << 16 | first level shown << 32 | level count
 * << 40 | pagani-gpu-irq at bit 56 (A830StatusKnobs; bits 48-55 zero); aux[1..3]
 * residency per level in permille, 10 bits each, six per word (level i: aux[1 + i / 6] bits (i % 6) * 10; at most 16 levels);
 * aux[4] MiB the GPU holds | the most it may << 32; aux[5] the slumber row (seconds | wakes << 24 | last wake
 * ms << 48). Row 3 uses the run-time counters. The RUN row (row 0) ends with " i<1|0>" when pagani-gpu-irq is set
 * (i1: 332 live, i0: given but polled, irq_off bit 0), when it fits whole, then
 * " <t>C", the hottest GPU sensor in whole degrees (aux[0] bits 57-63, A830StatusTemp; 0 = no valid reading yet). */
enum : unsigned {A830StatusKnobsShift=48,A830StatusTempShift=57};
static inline uint64_t A830StatusKnobs(uint32_t irq)
{
    return (uint64_t)(irq?1:0)<<(A830StatusKnobsShift+8);
}
static inline uint64_t A830StatusTemp(int32_t deci)
{
    const int32_t celsius=deci>0?(deci+5)/10:0;
    return (uint64_t)(celsius<127?celsius:127)<<A830StatusTempShift;
}
struct Adreno830Status {
    uint32_t magic;                 /* Adreno830StatusMagic */
    uint16_t version,bytes;         /* Adreno830StatusVersion, sizeof */
    uint8_t stage,state;            /* A830Stage, A830State */
    uint16_t step;                  /* step within the stage (ARCHITECTURE 8.3) */
    uint16_t reason,attempts;       /* A830Reason; GMU cold-boot attempts */
    uint32_t ioreturn;
    uint32_t reserved0;
    uint64_t reg,value,expect;      /* last physical address (or SMC function, HFI header) touched, value read, value expected */
    uint64_t aux[6];                /* stage specific, see the page layouts */
    uint32_t stage_us[A830StageCount],boot_ms;   /* time per stage, total (after a recovery: of the latest restart) */
    uint32_t seq;                   /* +1 whenever the rows change; the overlay redraws on it */
    uint32_t soc_id,feature_code,speed_bin,smmu_slots;
    uint32_t irq_off;               /* interrupts not wired or turned off by the storm guard: A830IrqOff* */
    uint32_t sticky[4];             /* record only, last non-zero: sGFSR, CB0 FSR, CB2 FSR, GMU AO status */
    uint8_t qmp,reserved3;          /* QMP: 0 not run, 1 done, 2 timeout, 3 refused */
    uint8_t reserved2,knobs_set;    /* knobs_set: S0 accepted the knobs */
    uint32_t reserved1;
    /* run-time counters (relaxed atomic adds from IRQ, submit and DCVS paths) */
    uint64_t submits,reserved4,irqs,fence_irqs,waits,wait_timeouts,late_wakeups;   /* the waits: the bring-up's own */
    uint32_t faults,smmu_faults,gmu_faults,hangs,recoveries,hfi_errors,wptr_retries,underruns;
    uint32_t mhz,busy_permille,gmu_level,bus_level,votes,vote_failures;
    char rows[Adreno830StatusRows][Adreno830StatusRowBytes];   /* laid out rows: row 0 always, rows 1-3 the diagnostic page */
};
static_assert(offsetof(Adreno830Status,reserved0)==20 && offsetof(Adreno830Status,reg)==24 &&
              offsetof(Adreno830Status,stage_us)==96 && offsetof(Adreno830Status,irq_off)==164 &&
              offsetof(Adreno830Status,qmp)==184 && offsetof(Adreno830Status,reserved1)==188 &&
              offsetof(Adreno830Status,submits)==192 && offsetof(Adreno830Status,rows)==304 &&
              sizeof(Adreno830Status)==576,"Adreno830Status layout is read by the plugin and host tools");

#ifdef __cplusplus
extern "C" {
#endif
extern Adreno830Status adreno830_status;
/* The overlay hooks of PD/drivers/BootProgress; this repository links weak empty defaults. */
void boot_progress_gpu_rows(const char (*rows)[Adreno830StatusRowBytes],unsigned count);
void boot_progress_display_status(const char *detail,uint64_t value);
/* BootProgress's persistent log (RamoopsLog.c, pagani-ramoops=1; PeripheralStatus.h): one line into the Android ramoops
 * region, in DRAM when the call returns; interrupt safe; a no-op while the log is off. The bring-up register trace
 * (A830Trace.h) writes through it only while boot_progress_trace_enabled() says the log runs. Weak defaults here: no line,
 * log off. */
void boot_progress_trace(const char *text);
int boot_progress_trace_enabled(void);
/* The registry property Adreno830Status of the published service, refreshed whenever the rows change (a weak no-op here). */
void adreno830_board_status(const Adreno830Status *status);
/* UniXNU-piano (macOS 27): hooks of the kext's board glue (board/Sm8750Gpu.cpp), weak defaults in Adreno830Status.cpp.
 * boot_progress_gpu_event: one line of an event the session's console must show whatever the trace and status settings are (a call
 * that failed, an open refused, a recovery and its snapshot, a page fault, the device lost, the clients); the board prints it as
 * "Sm8750Gpu: gpu <text>", and the callers rate-limit. Any context but a primary interrupt handler: the board only copies the line
 * into its ring. */
void boot_progress_gpu_event(const char *text);
#ifdef __cplusplus
}
#endif

/* Overlay mode = pagani-gpu-status: 0 never hand rows over, 1 row 0 only, 2 row 0 plus the diagnostic page. */
void adreno830_status_mode(unsigned mode);
unsigned adreno830_status_current_mode(void);
/* Back to Idle with zeroed fields (kept: magic, version, bytes, the mode, seq); the start of a boot. */
void adreno830_status_reset(void);
void adreno830_status_begin(uint8_t stage);
void adreno830_status_step(uint16_t step);                        /* store only; no publish */
void adreno830_status_end(uint8_t stage,uint32_t elapsed_us);
void adreno830_status_stop(uint8_t stage,uint16_t reason);        /* A830ReasonStopped for pagani-gpu-stop */
void adreno830_status_fail(uint8_t stage,uint16_t step,uint16_t reason,IOReturn ior,uint64_t reg,uint64_t value,uint64_t expect);
/* Run time (thread context only: they publish). Running: S10 done ("GPU RUN ..."). Lost: a global device loss of
 * ARCHITECTURE 4.13.4 ("GPU LOST S<s>.<step> ..."; faults is counted by the caller). Recovering: a recovery re-runs stage
 * `stage`, elapsed_ms since it started ("GPU RECOVER <n> S<s> <ms>ms"; recoveries is counted by the caller). Slumber
 * (P1): "GPU SLP <s>s w<wakes> <ms>ms". */
void adreno830_status_running(void);
void adreno830_status_lost(uint8_t stage,uint16_t step,uint16_t reason,IOReturn ior);
void adreno830_status_recovering(uint8_t stage,uint32_t elapsed_ms);
void adreno830_status_slumber(uint32_t seconds,uint32_t wakes,uint32_t last_wake_ms);
/* Interrupt-safe stores (no publish; the next thread-context publish shows them). */
void adreno830_status_irq_off(uint32_t bits);                     /* A830IrqOff* */
void adreno830_status_sticky(unsigned index,uint32_t value);      /* keeps the last non-zero value */
static inline void adreno830_status_add32(uint32_t *counter,uint32_t n) {__atomic_fetch_add(counter,n,__ATOMIC_RELAXED);}
static inline void adreno830_status_add64(uint64_t *counter,uint64_t n) {__atomic_fetch_add(counter,n,__ATOMIC_RELAXED);}
/* pagani-gpu-irq as S0 accepted it: kept until the next reset and written into the run page's aux[0] (A830StatusKnobs) by every
 * adreno830_status_dcvs. Store only. */
void adreno830_status_knobs(uint32_t irq);
/* The DCVS thread's last valid GPU temperature (deci-degrees C): carried into the run page by the next adreno830_status_dcvs. */
void adreno830_status_temperature(int32_t deci);
/* The run page inputs (DCVS thread, once a second): frequency, busy, levels and the residency of levels
 * first..first+count-1 in permille (count <= 16), and the memory row. They publish only when the text changed. */
void adreno830_status_dcvs(uint32_t mhz,uint32_t busy_permille,uint32_t gmu_level,uint32_t bus_level,uint32_t min_mhz,
                           uint32_t max_mhz,unsigned first,unsigned count,const uint16_t *residency_permille);
void adreno830_status_memory(uint32_t wired_mib,uint32_t budget_mib);
/* Pure: lays out the rows a status block shows in this mode and returns how many rows the overlay gets (0, 1 or 4).
 * Every row is NUL terminated and at most Adreno830StatusRowMax characters. Once S0 accepted the knobs (knobs_set), the RUN
 * row adds the performance knobs of the run page (" m<n>", " i<1|0>"), each when it fits whole. */
unsigned adreno830_status_format(const Adreno830Status *status,char rows[Adreno830StatusRows][Adreno830StatusRowBytes],unsigned mode);
/* Lays out adreno830_status.rows; when the text changed, seq += 1, (mode != 0) the rows go to boot_progress_gpu_rows
 * and the registry property is refreshed. Thread context only. */
void adreno830_status_publish(void);
/* Short overlay name of a stage (INPUTS, POWER, ...), and the long name used in the boot stage history. */
const char *adreno830_stage_name(uint8_t stage);
const char *adreno830_stage_title(uint8_t stage);
#endif
