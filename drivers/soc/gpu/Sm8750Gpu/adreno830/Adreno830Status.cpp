/* SPDX-License-Identifier: MIT */
#include "Adreno830Status.h"
#include <string.h>

namespace {
constexpr Adreno830Status initialStatus()
{
    Adreno830Status s{};
    s.magic=Adreno830StatusMagic;
    s.version=Adreno830StatusVersion;
    s.bytes=uint16_t(sizeof(Adreno830Status));
    return s;
}
}

extern "C" {
Adreno830Status adreno830_status=initialStatus();
/* Weak empty defaults for a build without the board (the host tests). */
__attribute__((weak)) void boot_progress_gpu_rows(const char (*)[Adreno830StatusRowBytes],unsigned) {}
__attribute__((weak)) void boot_progress_display_status(const char *,uint64_t) {}
__attribute__((weak)) void boot_progress_trace(const char *) {}
__attribute__((weak)) int boot_progress_trace_enabled(void) {return 0;}
__attribute__((weak)) void adreno830_board_status(const Adreno830Status *) {}
__attribute__((weak)) void boot_progress_gpu_event(const char *) {}
}

namespace {
const char *const stageNames[A830StageCount]={"INPUTS","POWER","SECCX","SMMU","FWMEM","GMU-HFI","CP","ZAP","FENCE","METAL","DCVS"};
const char *const stageTitles[A830StageCount]={"GPU board inputs","GPU power","GPU secure CX","GPU SMMU","GPU firmware memory",
    "GPU GMU HFI","GPU command processor","GPU ZAP secure exit","GPU memory fence","GPU Metal service","GPU DCVS"};
unsigned overlayMode=1;
unsigned publishedCount;
bool published;
uint32_t publishLock;
uint64_t runKnobs;   /* A830StatusKnobs of the knobs S0 accepted; ORed into the run page's aux[0] by adreno830_status_dcvs */
uint64_t runTemp;    /* A830StatusTemp of the DCVS thread's last valid reading; ORed in the same way */

/* One overlay row: appends never pass Adreno830StatusRowMax characters and the text stays
 * NUL terminated. The layouts below are sized so that no field is ever cut (tests/test_status.cpp checks the worst cases); the
 * fields that may not fit (the DCVS residency, the client figures, sw) check room() first. */
class Row {
    char *text_;
    unsigned used_=0;
public:
    explicit Row(char *text):text_(text) {text_[0]=0;}
    unsigned room() const {return Adreno830StatusRowMax-used_;}
    unsigned used() const {return used_;}
    Row &put(char c) {if(used_<Adreno830StatusRowMax){text_[used_++]=c;text_[used_]=0;}return *this;}
    Row &str(const char *s) {while(s && *s)put(*s++);return *this;}
    Row &dec(uint64_t value) {
        char digits[20];unsigned n=0;
        do {digits[n++]=char('0'+value%10);value/=10;} while(value);
        while(n)put(digits[--n]);
        return *this;
    }
    Row &hex(uint64_t value,unsigned width) {
        char digits[16];unsigned n=0;
        do {digits[n++]="0123456789ABCDEF"[value&15];value>>=4;} while(value || n<width);
        while(n)put(digits[--n]);
        return *this;
    }
    Row &optional(bool valid,uint64_t value) {return valid?dec(value):put('-');}
    Row &optionalHex(bool valid,uint64_t value,unsigned width) {return valid?hex(value,width):put('-');}
    /* A growing counter in at most `width` (2..19) characters: in full while it has at most width digits, else in thousands,
     * millions, ... (k, M, G, T, P, E; rounded down) with at most width - 1 digits, so it never pushes a later field off. */
    Row &count(uint64_t value,unsigned width) {
        uint64_t limit=1;
        for(unsigned i=0;i<width;++i)limit*=10;
        if(value<limit)return dec(value);
        limit/=10;
        static const char suffixes[]="kMGTPE";
        for(unsigned i=0;suffixes[i];++i) {
            value/=1000;
            if(value<limit)return dec(value).put(suffixes[i]);
        }
        return dec(limit-1).put('E');
    }
};

uint64_t clamp(uint64_t value,uint64_t limit) {return value<limit?value:limit;}
uint32_t lo(uint64_t word) {return uint32_t(word);}
uint32_t hi(uint64_t word) {return uint32_t(word>>32);}

void row0(const Adreno830Status *s,Row r)
{
    const char *name=adreno830_stage_name(s->stage);
    r.str("GPU ");
    switch(s->state) {
    case A830Failed:
        /* Physical addresses fit 36 bits (9 digits); a value that fits 32 bits is shown as 8 digits, otherwise 16. */
        r.put('S').dec(s->stage).put('.').hex(s->step,2).put(' ').str(name).str(" FAIL ").hex(s->ioreturn,8).put(' ')
         .hex(s->reg&0xfffffffffULL,1).put('=').hex(s->value,s->value>>32?16:8).str(" r").dec(s->reason);
        break;
    case A830Stopped:
        r.put('S').dec(s->stage).put(' ').str(name).str(" STOP ok ").dec(s->boot_ms).str("ms");
        break;
    case A830Lost:
        r.str("LOST S").dec(s->stage).put('.').hex(s->step,2).put(' ').hex(s->ioreturn,8).str(" r").dec(s->reason)
         .str(" f").dec(s->faults);
        break;
    case A830Recovering:
        r.str("RECOVER ").dec(s->recoveries).str(" S").dec(s->stage).put(' ').dec(s->boot_ms).str("ms");
        break;
    case A830Slumber:   /* aux[5]: seconds | wakes << 24 | last wake ms << 48 */
        r.str("SLP ").dec(s->aux[5]&0xffffff).str("s w").dec((s->aux[5]>>24)&0xffffff).put(' ').dec(s->aux[5]>>48).str("ms");
        break;
    case A830Done:
        if(s->stage==A830SRunning) {
            /* Every field is clamped so the worst case is exactly 66 characters; an interrupt the storm guard turned
             * off (reason 23) is appended when it fits. */
            r.str("RUN ").dec(clamp(s->mhz,9999)).str("M b").dec(clamp(s->busy_permille/10,100)).str(" g")
             .dec(clamp(s->gmu_level,255)).str("/b").dec(clamp(s->bus_level,255)).str(" s").dec(s->submits%1000000000000ULL)
             .str(" f").dec(s->faults).str(" h").dec(s->hangs);
            if(s->irq_off && r.room()>=4)r.str(" r23");
        } else r.put('S').dec(s->stage).put(' ').str(name).str(" DONE ").dec(s->boot_ms).str("ms");
        break;
    case A830Busy:
        r.put('S').dec(s->stage).put('.').hex(s->step,2).put(' ').str(name).str(" RUN ").dec(s->boot_ms).str("ms");
        break;
    default:
        r.put('S').dec(s->stage).put(' ').str(name).str(" IDLE");
        break;
    }
    /* The RUN row then shows " i1" for pagani-gpu-irq=1 with 332 live, " i0" once it fell back to polling, when it fits whole. */
    if(s->knobs_set && s->state==A830Done && s->stage==A830SRunning) {
        const bool irq=(s->aux[0]>>(A830StatusKnobsShift+8))&1;
        if(irq && r.room()>=3u)r.str(" i").put(s->irq_off&A830IrqOffGpu?'0':'1');
        const uint32_t celsius=uint32_t(s->aux[0]>>A830StatusTempShift)&0x7f;
        if(celsius && r.room()>=2u+(celsius>=100?3u:celsius>=10?2u:1u))r.put(' ').dec(celsius).put('C');
    }
}

using Rows=char[][Adreno830StatusRowBytes];

void inputsPage(const Adreno830Status *s,Rows rows)
{
    const uint64_t valid=s->aux[0];
    Row(rows[1]).str("SOC ").optional(valid&A830S0SocId,s->soc_id).str(" FC ").optional(valid&A830S0FeatureCode,s->feature_code)
        .str(" BIN ").optional(valid&A830S0SpeedBin,s->speed_bin).str(" FW ")
        .str(!(valid&A830S0FirmwareChecked)?"-":valid&A830S0FirmwareOk?"ok":"bad");
    Row arc(rows[2]);
    arc.str("ARC");
    static const char *const rails[]={" gfx "," mx "," cx "," gmxc "};
    for(unsigned i=0;i<4;++i) {
        const unsigned count=unsigned(s->aux[1]>>(8*i))&0xff;
        arc.str(rails[i]).optional((valid&A830S0Arc) && count!=0xff,count);
    }
    Row bcm(rows[3]);
    bcm.str("BCM");
    static const char *const names[]={" SH0 "," MC0 "};
    for(unsigned i=0;i<2;++i) {
        if(valid&A830S0Bcm)bcm.str(names[i]).dec(lo(s->aux[2+i])).put('/').dec(uint16_t(s->aux[2+i]>>32));
        else bcm.str(names[i]).put('-');
    }
    bcm.str(" ACV ").optional(valid&A830S0Bcm,uint8_t(s->aux[4])).str(" CN0 ").optional(valid&A830S0Bcm,uint8_t(s->aux[4]>>8));
}

/* S1/S2: "PWR st<step> <blk>+<off>=<val> PLL <mode>", "SCM x0 <x0> x1 <x1> n<calls> FUSE <fuse>",
 * "TCS <slot> st<status> c<cmd0> <cmd1> <cmd2>". */
void powerPage(const Adreno830Status *s,Rows rows)
{
    const bool power=s->aux[5]&A830S1Power,scm=s->aux[5]&A830S1Scm,tcs=s->aux[5]&A830S1Tcs;
    static const char *const blocks[]={"GCC","GPUCC"};
    Row pwr(rows[1]);
    pwr.str("PWR st");
    if(power) {
        const unsigned block=unsigned(s->aux[0]>>8)&0xff;
        pwr.dec(s->aux[0]&0xff).put(' ').str(block<2?blocks[block]:"?").put('+').hex(hi(s->aux[0])&0xfffff,1).put('=')
           .hex(lo(s->aux[1]),8).str(" PLL ").hex(hi(s->aux[1]),8);
    } else pwr.str("- - PLL -");
    Row smc(rows[2]);
    smc.str("SCM x0 ");
    if(scm) {
        smc.hex(lo(s->aux[2]),1).str(" x1 ").hex(lo(s->aux[3]),1).str(" n").dec(clamp(hi(s->aux[3]),99999)).str(" FUSE ")
           .hex(lo(s->aux[4]),8);
    } else smc.str("- x1 - n- FUSE -");
    Row t(rows[3]);
    t.str("TCS ");
    if(tcs) {
        const uint64_t w=s->aux[5];
        const unsigned slot=unsigned(w&0xf);
        t.optional(slot!=0xf,slot).str(" st").dec((w>>4)&0xf).str(" c").hex((w>>8)&0x1ffff,1).put(' ').hex((w>>25)&0x1ffff,1)
         .put(' ').hex((w>>42)&0x1ffff,1);
    } else t.str("- st- c- - -");
}

/* S3: "SMMU ID <idr0> <idr1> <idr2> CR0 <scr0>", "ACR <sacr> GFSR <gfsr> SLOT <g>/<l>/<m> S2C <s2cr>[ AP<state>]",
 * "CB0 <sctlr> <actlr> FSR <fsr> CB2 <sctlr> <fsr> F<smmu_faults>". AP: the CP_SMMU_APERTURE outcome once recorded (aux[3] bits
 * 56-58, A830StatusAperture); the ACR row is then 54 characters. */
void smmuPage(const Adreno830Status *s,Rows rows)
{
    Row(rows[1]).str("SMMU ID ").hex(lo(s->aux[0]),8).put(' ').hex(hi(s->aux[0]),8).put(' ').hex(lo(s->aux[1]),8).str(" CR0 ")
        .hex(hi(s->aux[1]),8);
    const uint32_t slots=hi(s->aux[3]);
    Row acr(rows[2]);
    acr.str("ACR ").hex(lo(s->aux[2]),8).str(" GFSR ").hex(hi(s->aux[2]),8).str(" SLOT ").dec(slots&0xff).put('/')
       .dec((slots>>8)&0xff).put('/').dec((slots>>16)&0xff).str(" S2C ").hex(lo(s->aux[3]),8);
    const uint64_t aperture=s->aux[3]>>A830StatusApertureShift;
    if(aperture&4)acr.str(" AP").dec(aperture&3);
    Row(rows[3]).str("CB0 ").hex(lo(s->aux[4]),8).put(' ').hex(hi(s->aux[4]),8).str(" FSR ").hex(s->sticky[A830StickyCb0Fsr],8)
        .str(" CB2 ").hex(lo(s->aux[5]),8).put(' ').hex(s->sticky[A830StickyCb2Fsr],8).str(" F").dec(clamp(s->smmu_faults,99999999));
}

/* S4: "CXT <counter> SKEW <ticks>", "GMU BLK <n> DDR <bytes> TCM <bytes>", "SQE <bytes> AQE <bytes>". */
void firmwarePage(const Adreno830Status *s,Rows rows)
{
    Row(rows[1]).str("CXT ").hex(s->aux[0],16).str(" SKEW ").dec(clamp(s->aux[1],999999999));
    Row(rows[2]).str("GMU BLK ").dec(clamp(lo(s->aux[2]),99999)).str(" DDR ").hex(hi(s->aux[2]),1).str(" TCM ").hex(lo(s->aux[4]),1);
    Row(rows[3]).str("SQE ").hex(lo(s->aux[3]),1).str(" AQE ").hex(hi(s->aux[3]),1);
}

void hfiStatus(Row &r,const char *name,uint16_t status)
{
    r.str(name);
    if(status==A830HfiNotSent)r.put('-');
    else r.hex(status,1);
}

/* S5: "GMU FW <core> HFI <hfi> INIT <result> <ms>ms", "HFI M1 <st> M2 <st> M6 <st> M8 <st> M9 <st>",
 * "OOB <us>us GX <pwrclk> RPMH <state> AO <ao>". */
void gmuPage(const Adreno830Status *s,Rows rows)
{
    Row fw(rows[1]);
    fw.str("GMU FW ").hex(lo(s->aux[0]),8).str(" HFI ").hex(hi(s->aux[0]),8).str(" INIT ").hex(lo(s->aux[1]),8).put(' ')
      .dec((s->aux[1]>>32)&0xffff).str("ms");
    Row hfi(rows[2]);
    hfi.str("HFI");
    hfiStatus(hfi," M1 ",uint16_t(s->aux[2]));hfiStatus(hfi," M2 ",uint16_t(s->aux[2]>>16));
    hfiStatus(hfi," M6 ",uint16_t(s->aux[2]>>32));hfiStatus(hfi," M8 ",uint16_t(s->aux[2]>>48));
    hfiStatus(hfi," M9 ",uint16_t(s->aux[3]));
    Row oob(rows[3]);
    oob.str("OOB ").dec(clamp(hi(s->aux[3]),999999)).str("us GX ").hex(lo(s->aux[4]),8).str(" RPMH ").hex(hi(s->aux[4]),1)
       .str(" AO ").hex(s->sticky[A830StickyGmuAo],8);
}

/* S6/S7: "CP RPTR <r> WPTR <w> RBBM <status> HW <fault>", "SQE PC <br>/<bv> PROT <prot> UNMASK <shadow>",
 * "ZAP x0 <x0> x1 <x1> step <n> wq <n>". */
void cpPage(const Adreno830Status *s,Rows rows)
{
    Row(rows[1]).str("CP RPTR ").dec(clamp(lo(s->aux[0]),99999)).str(" WPTR ").dec(clamp(hi(s->aux[0]),99999)).str(" RBBM ")
        .hex(lo(s->aux[1]),8).str(" HW ").hex(hi(s->aux[1]),1);
    Row(rows[2]).str("SQE PC ").hex(lo(s->aux[2]),1).put('/').hex(hi(s->aux[2]),1).str(" PROT ").hex(lo(s->aux[3]),1)
        .str(" UNMASK ").hex(hi(s->aux[3]),1);
    Row zap(rows[3]);
    zap.str("ZAP x0 ").hex(lo(s->aux[4]),1).str(" x1 ").hex(lo(s->aux[5]),1).str(" step ").dec((s->aux[5]>>32)&0xff)
       .str(" wq ").dec((s->aux[5]>>40)&0xff);
}

char coherence(uint64_t bits,unsigned test)
{
    switch((bits>>(2*test))&3) {
    case A830CohPass: return 'p';
    case A830CohFail: return 'f';
    default: return '-';
    }
}

/* S8: "IRQ 332 rb <readback> n<count> wake <us>us off <irq_off>", "COH V4 <p/f> V9a <p/f> V9b <p/f/-> V9c <p/f/->
 * ", "TS CP <hi:lo> AO <hi:lo>". */
void fencePage(const Adreno830Status *s,Rows rows)
{
    Row(rows[1]).str("IRQ 332 rb ").hex(lo(s->aux[0])&0xffff,4).str(" n").dec(clamp(s->aux[1],9999999999ULL)).str(" wake ")
        .dec(clamp(hi(s->aux[0]),9999999)).str("us off ").hex(s->irq_off,8);
    Row coh(rows[2]);
    coh.str("COH V4 ").put(coherence(s->aux[2],0)).str(" V9a ").put(coherence(s->aux[2],1)).str(" V9b ")
       .put(coherence(s->aux[2],2)).str(" V9c ").put(coherence(s->aux[2],3));
    Row(rows[3]).str("TS CP ").hex(hi(s->aux[3]),8).put(':').hex(lo(s->aux[3]),8).str(" AO ").hex(hi(s->aux[4]),8).put(':')
        .hex(lo(s->aux[4]),8);
}


/* Run page (S10 and Running): "DCVS <min>-<max> t<permille>/<permille>...", "MEM <MiB> of <MiB>", "IRQ <n> fence <n> wptr <n>". The
 * residency is cut with '+' when the row is full. */
void runPage(const Adreno830Status *s,Rows rows)
{
    Row d(rows[1]);
    d.str("DCVS ").dec(s->aux[0]&0xffff).put('-').dec((s->aux[0]>>16)&0xffff);
    d.str(" t");
    const unsigned count=unsigned(s->aux[0]>>40)&0xff;
    for(unsigned i=0;i<count && i<16;++i) {
        const uint64_t permille=(s->aux[1+i/6]>>((i%6)*10))&0x3ff;
        if(d.room()<(permille>=1000?4u:permille>=100?3u:permille>=10?2u:1u)+(i?1u:0u)+1u) {d.put('+');break;}
        if(i)d.put('/');
        d.dec(permille);
    }
    Row(rows[2]).str("MEM ").dec(lo(s->aux[4])).str(" of ").dec(hi(s->aux[4])).str(" MiB");
    Row(rows[3]).str("IRQ ").dec(clamp(s->irqs,999999999999ull)).str(" fence ").dec(clamp(s->fence_irqs,999999999999ull)).str(" wptr ")
        .dec(clamp(s->wptr_retries,9999999));
}

/* Stages without a page of their own (S9) show the stage words: the six aux words. */
void genericPage(const Adreno830Status *s,Rows rows)
{
    for(unsigned i=0;i<3;++i)
        Row(rows[1+i]).str("AUX").dec(2*i).put(' ').hex(s->aux[2*i],16).str(" AUX").dec(2*i+1).put(' ').hex(s->aux[2*i+1],16);
}

/* Which page a stage shows; stages on the same page share their aux words. */
unsigned pageOf(uint8_t stage)
{
    switch(stage) {
    case A830SInputs: return 0;
    case A830SPower: case A830SSecureCx: return 1;
    case A830SSmmu: return 2;
    case A830SFirmware: return 3;
    case A830SGmu: return 4;
    case A830SCp: case A830SZap: return 5;
    case A830SFence: return 6;
    case A830SDcvs: case A830SRunning: return 8;
    default: return 7;
    }
}

void page(const Adreno830Status *s,Rows rows)
{
    switch(pageOf(s->stage)) {
    case 0: inputsPage(s,rows);break;
    case 1: powerPage(s,rows);break;
    case 2: smmuPage(s,rows);break;
    case 3: firmwarePage(s,rows);break;
    case 4: gmuPage(s,rows);break;
    case 5: cpPage(s,rows);break;
    case 6: fencePage(s,rows);break;
    case 8: runPage(s,rows);break;
    default: genericPage(s,rows);break;
    }
}

/* The lock serialises publishers (stage thread, DCVS thread, bottom halves); never taken in a primary interrupt. */
void lock() {while(__atomic_exchange_n(&publishLock,1u,__ATOMIC_ACQUIRE)) {}}
void unlock() {__atomic_store_n(&publishLock,0u,__ATOMIC_RELEASE);}
}

const char *adreno830_stage_name(uint8_t stage) {return stage<A830StageCount?stageNames[stage]:stage==A830SRunning?"RUN":"?";}
const char *adreno830_stage_title(uint8_t stage) {return stage<A830StageCount?stageTitles[stage]:"GPU";}

unsigned adreno830_status_format(const Adreno830Status *status,char rows[Adreno830StatusRows][Adreno830StatusRowBytes],unsigned mode)
{
    if(!rows)return 0;
    memset(rows,0,Adreno830StatusRows*Adreno830StatusRowBytes);
    if(!status)return 0;
    row0(status,Row(rows[0]));
    page(status,rows);
    return mode==0?0:mode==1?1:unsigned(Adreno830StatusRows);
}

void adreno830_status_mode(unsigned mode) {__atomic_store_n(&overlayMode,mode>2?2:mode,__ATOMIC_RELAXED);}
unsigned adreno830_status_current_mode(void) {return __atomic_load_n(&overlayMode,__ATOMIC_RELAXED);}

void adreno830_status_reset(void)
{
    lock();
    Adreno830Status *s=&adreno830_status;
    const uint32_t seq=s->seq;
    memset(s,0,sizeof *s);
    s->magic=Adreno830StatusMagic;s->version=Adreno830StatusVersion;s->bytes=uint16_t(sizeof *s);
    s->seq=seq;   /* stays monotonic: a reader compares it with the last value it drew */
    published=false;publishedCount=0;
    __atomic_store_n(&runKnobs,uint64_t(0),__ATOMIC_RELAXED);
    __atomic_store_n(&runTemp,uint64_t(0),__ATOMIC_RELAXED);
    unlock();
}

void adreno830_status_knobs(uint32_t irq)
{
    __atomic_store_n(&runKnobs,A830StatusKnobs(irq),__ATOMIC_RELAXED);
}

void adreno830_status_temperature(int32_t deci)
{
    __atomic_store_n(&runTemp,A830StatusTemp(deci),__ATOMIC_RELAXED);
}

void adreno830_status_publish(void)
{
    const unsigned mode=__atomic_load_n(&overlayMode,__ATOMIC_RELAXED);
    char rows[Adreno830StatusRows][Adreno830StatusRowBytes];
    lock();
    const unsigned count=adreno830_status_format(&adreno830_status,rows,mode);
    bool changed=false;
    if(!published || count!=publishedCount || memcmp(rows,adreno830_status.rows,sizeof rows)) {
        memcpy(adreno830_status.rows,rows,sizeof rows);
        __atomic_store_n(&adreno830_status.seq,adreno830_status.seq+1,__ATOMIC_RELEASE);
        published=true;publishedCount=count;changed=true;
        if(count)boot_progress_gpu_rows(adreno830_status.rows,count);
    }
    unlock();
    /* The registry property allocates; outside the lock. */
    if(changed)adreno830_board_status(&adreno830_status);
}

void adreno830_status_begin(uint8_t stage)
{
    Adreno830Status *s=&adreno830_status;
    /* Entering the first stage is not a stage switch: a run that stops or fails in S0 publishes exactly once. */
    const bool switched=s->state!=A830Idle;
    if(switched && pageOf(stage)!=pageOf(s->stage))memset(s->aux,0,sizeof s->aux);
    s->stage=stage;s->state=A830Busy;s->step=0;
    if(switched)adreno830_status_publish();
}

void adreno830_status_step(uint16_t step) {adreno830_status.step=step;}

void adreno830_status_end(uint8_t stage,uint32_t elapsed_us)
{
    Adreno830Status *s=&adreno830_status;
    if(stage<A830StageCount)s->stage_us[stage]=elapsed_us;
    uint64_t total=0;
    for(unsigned i=0;i<A830StageCount;++i)total+=s->stage_us[i];
    s->boot_ms=uint32_t(total/1000);
}

void adreno830_status_stop(uint8_t stage,uint16_t reason)
{
    Adreno830Status *s=&adreno830_status;
    s->stage=stage;s->state=A830Stopped;s->reason=reason;
    adreno830_status_publish();
}

void adreno830_status_fail(uint8_t stage,uint16_t step,uint16_t reason,IOReturn ior,uint64_t reg,uint64_t value,uint64_t expect)
{
    Adreno830Status *s=&adreno830_status;
    s->stage=stage;s->state=A830Failed;s->step=step;s->reason=reason;s->ioreturn=uint32_t(ior);
    s->reg=reg;s->value=value;s->expect=expect;
    adreno830_status_publish();
    /* Also into the boot stage history, which the 30 s no-frame fallback page lists. */
    boot_progress_display_status(adreno830_stage_title(stage),uint32_t(ior));
}

void adreno830_status_running(void)
{
    Adreno830Status *s=&adreno830_status;
    if(pageOf(s->stage)!=pageOf(A830SRunning))memset(s->aux,0,sizeof s->aux);
    s->stage=A830SRunning;s->state=A830Done;s->step=0;s->reason=A830ReasonNone;s->ioreturn=0;
    adreno830_status_publish();
}

void adreno830_status_lost(uint8_t stage,uint16_t step,uint16_t reason,IOReturn ior)
{
    Adreno830Status *s=&adreno830_status;
    s->stage=stage;s->state=A830Lost;s->step=step;s->reason=reason;s->ioreturn=uint32_t(ior);
    adreno830_status_publish();
    boot_progress_display_status("GPU lost",uint32_t(ior));
}

void adreno830_status_recovering(uint8_t stage,uint32_t elapsed_ms)
{
    Adreno830Status *s=&adreno830_status;
    if(pageOf(stage)!=pageOf(s->stage))memset(s->aux,0,sizeof s->aux);
    s->stage=stage;s->state=A830Recovering;s->boot_ms=elapsed_ms;
    adreno830_status_publish();
}

void adreno830_status_slumber(uint32_t seconds,uint32_t wakes,uint32_t last_wake_ms)
{
    Adreno830Status *s=&adreno830_status;
    s->aux[5]=uint64_t(clamp(seconds,0xffffff))|uint64_t(clamp(wakes,0xffffff))<<24|uint64_t(clamp(last_wake_ms,0xffff))<<48;
    s->stage=A830SRunning;s->state=A830Slumber;
    adreno830_status_publish();
}

void adreno830_status_irq_off(uint32_t bits) {__atomic_fetch_or(&adreno830_status.irq_off,bits,__ATOMIC_RELAXED);}

void adreno830_status_sticky(unsigned index,uint32_t value)
{
    if(index<4 && value)__atomic_store_n(&adreno830_status.sticky[index],value,__ATOMIC_RELAXED);
}

void adreno830_status_dcvs(uint32_t mhz,uint32_t busy_permille,uint32_t gmu_level,uint32_t bus_level,uint32_t min_mhz,
                           uint32_t max_mhz,unsigned first,unsigned count,const uint16_t *residency_permille)
{
    Adreno830Status *s=&adreno830_status;
    s->mhz=mhz;s->busy_permille=busy_permille;s->gmu_level=gmu_level;s->bus_level=bus_level;
    if(pageOf(s->stage)==pageOf(A830SRunning)) {
        if(count>16 || !residency_permille)count=residency_permille?16:0;
        uint64_t words[3]={};
        for(unsigned i=0;i<count;++i)words[i/6]|=uint64_t(clamp(residency_permille[i],1000))<<((i%6)*10);
        s->aux[0]=clamp(min_mhz,0xffff)|clamp(max_mhz,0xffff)<<16|uint64_t(first&0xff)<<32|uint64_t(count)<<40|
                  __atomic_load_n(&runKnobs,__ATOMIC_RELAXED)|__atomic_load_n(&runTemp,__ATOMIC_RELAXED);
        s->aux[1]=words[0];s->aux[2]=words[1];s->aux[3]=words[2];
    }
    adreno830_status_publish();
}

void adreno830_status_memory(uint32_t wired_mib,uint32_t budget_mib)
{
    Adreno830Status *s=&adreno830_status;
    if(pageOf(s->stage)==pageOf(A830SRunning))s->aux[4]=wired_mib|uint64_t(budget_mib)<<32;
    adreno830_status_publish();
}
