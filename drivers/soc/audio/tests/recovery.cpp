// SPDX-License-Identifier: BSD-2-Clause-Patent
// After any failure the next event with new evidence (a new link, the next open) gives working audio again.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "AudioRecovery.h"
#include "Sm8750Gpr.h"

#define CHECK(x) do { if(!(x)) { std::fprintf(stderr,"%s:%d: %s\n",__FILE__,__LINE__,#x); std::exit(1); } } while(0)

namespace {
using namespace erhai;

// A DSP that answers each command with `status`, except the commands listed in `silent` (never answered).
struct Dsp {
    unsigned commands = 0, closes = 0, unmaps = 0;
    uint32_t status = 0;
    int silentFrom = -1, silentTo = -1;
};
int ampsOn(void *) { return 0; }
int ampsOff(void *) { return 0; }

uint32_t answer(const uint8_t *q, uint32_t n, uint8_t *out, uint32_t status) {
    GprPacket p{}, r{};
    CHECK(gpr_decode(q,n,&p)==GprOk);
    r.dst_domain=p.src_domain; r.src_domain=p.dst_domain; r.src_port=p.dst_port; r.dst_port=p.src_port; r.token=p.token;
    uint32_t w[2]={p.opcode,status};
    if(p.opcode==AR_OP_MEM_MAP && !status) { r.opcode=AR_OP_MEM_MAP_DONE; w[0]=0x77; return gpr_encode(out,GPR_MAX_PACKET,&r,w,4); }
    r.opcode=p.opcode==AR_OP_PRM_REQUEST?AR_OP_PRM_REQUEST_DONE:p.opcode==AR_OP_PRM_RELEASE?AR_OP_PRM_RELEASE_DONE:GPR_OP_BASIC_RESULT;
    return gpr_encode(out,GPR_MAX_PACKET,&r,w,8);
}
void drive(ArSeq &s, Dsp &d, uint32_t (*status)(const GprPacket &)=nullptr) {
    uint8_t pkt[GPR_MAX_PACKET], rsp[GPR_MAX_PACKET];
    for(unsigned guard=0; guard<200; ++guard) {
        const uint32_t n=ar_seq_next(&s,pkt,sizeof pkt);
        if(!n) return;
        GprPacket p{};
        CHECK(gpr_decode(pkt,n,&p)==GprOk);
        d.closes+=p.opcode==AR_OP_GRAPH_CLOSE;
        d.unmaps+=p.opcode==AR_OP_MEM_UNMAP;
        const int k=int(d.commands++);
        if(k>=d.silentFrom && k<=d.silentTo) { ar_seq_timeout(&s); continue; }
        CHECK(ar_seq_receive(&s,rsp,answer(pkt,n,rsp,status?status(p):d.status))!=ArSeqIgnored);
    }
    CHECK(false);
}
ArPlaybackPlan plan;
void speaker(ArSeq &s) {
    ar_speaker_defaults(&plan);
    plan.buffer_phys=0x40000000; plan.buffer_bytes=0x10000;
    plan.sink_on=ampsOn; plan.sink_off=ampsOff;
    unsigned n;
    const ArStep *steps=ar_speaker_steps(&n);
    ar_seq_init(&s,steps,n,AR_PORT_APM,AR_PORT_PRM,0x1000,&plan);
}

void queueFull() {
    struct M { int v; };
    RxRing<M,40> ring;
    for(int i=0;i<41;++i) if(M *m=ring.reserve()) { m->v=i; ring.commit(); }
    CHECK(ring.count==40 && ring.dropped==1);
    M m;
    CHECK(ring.pop(m) && m.v==0);
    CHECK(ring.reserve()!=nullptr);
    // Dropping a packet says nothing about the DSP: the session stays up.
    DspLink link; DspSession dsp;
    link.state(true);
    CHECK(dsp.observe(link,0,false)==DspSession::Back);
    CHECK(dsp.observe(link,0,false)==DspSession::None && !dsp.down);
}

void linkGenerations() {
    DspLink link; DspSession dsp;
    CHECK(dsp.observe(link,0,false)==DspSession::None && dsp.down);
    link.state(true);
    CHECK(dsp.observe(link,0,false)==DspSession::Back);
    // The channel bounced before the worker looked: lost and back in one pass.
    link.state(false); link.state(true);
    CHECK(dsp.observe(link,0,false)==(DspSession::Lost|DspSession::Back));
    // Down, then up again later.
    link.state(false);
    CHECK(dsp.observe(link,0,false)==DspSession::Lost && dsp.down);
    CHECK(dsp.observe(link,0,false)==DspSession::None);
    link.state(true);
    CHECK(dsp.observe(link,0,false)==DspSession::Back);
    // A fatal report with the channel still up: lost until the channel goes down and up (a new DSP).
    CHECK(dsp.observe(link,1,true)==DspSession::Lost);
    CHECK(dsp.observe(link,1,false)==DspSession::None && dsp.down);
    link.state(false);
    CHECK(dsp.observe(link,1,false)==DspSession::None);
    link.state(true);
    CHECK(dsp.observe(link,1,true)==DspSession::None);   // the fatal bit still set: not yet
    CHECK(dsp.observe(link,1,false)==DspSession::Back);
    // Fatal reports from before the worker started are history, not a loss.
    DspLink later; DspSession fresh;
    later.state(true);
    CHECK(fresh.observe(later,3,false)==DspSession::Back);
}

void unconfirmedCloseThenOpen() {
    // The stop's GRAPH_CLOSE answers never come: the close is unconfirmed.
    ArSeq s; Dsp d;
    speaker(s);
    drive(s,d);
    CHECK(s.state==ArSeqUp && s.handle==0x77);
    d.silentFrom=int(d.commands)+3; d.silentTo=int(d.commands)+100;
    ar_seq_stop(&s);
    drive(s,d);
    CHECK(s.state==ArSeqDown && s.undo_errors);
    GraphLeftovers left; Amplifiers amps; amps.probed(true);
    left.closed(s); amps.closed(s);
    CHECK(left.uncertain && left.handle==0x77 && !amps.ready);
    // The next open clears it: every undo goes out, refusals ("not open") do not stop the pass.
    Dsp next; next.status=0x9;
    ArSeq c; unsigned n;
    const ArStep *steps=ar_speaker_steps(&n);
    ar_seq_init_cleanup(&c,steps,n,AR_PORT_APM,AR_PORT_PRM,0x1200,&plan,left.handle);
    drive(c,next);
    CHECK(c.state==ArSeqDown && next.closes==2 && next.unmaps==1 && c.undo_errors);
    left.cleaned(c);
    CHECK(!left.uncertain && left.handle==0);
    // ... and the plan comes up again.
    CHECK(amps.probeAtOpen());
    amps.probed(true);
    Dsp fine;
    speaker(s);
    drive(s,fine);
    CHECK(s.state==ArSeqUp);
    // A cleanup that is not answered either keeps the next open's cleanup due.
    Dsp mute; mute.silentFrom=0; mute.silentTo=100;
    ar_seq_init_cleanup(&c,steps,n,AR_PORT_APM,AR_PORT_PRM,0x1400,&plan,0x77);
    drive(c,mute);
    left.uncertain=true; left.cleaned(c);
    CHECK(left.uncertain);
}

void ampFailureProbesAgain() {
    Amplifiers amps;
    CHECK(amps.probeAtOpen());
    amps.probed(false);
    CHECK(amps.probeAtOpen());   // the next open probes again
    amps.probed(true);
    CHECK(!amps.probeAtOpen());
    ArSeq s{}; s.error=ArSeqErrLocal;   // the start of the amplifiers failed
    amps.closed(s);
    CHECK(amps.probeAtOpen());
}

void heldClockReleased() {
    unsigned held, keep, all;
    const ArStep *r=ar_speaker_steps_held(1,0,&held);
    ar_speaker_steps_held(1,1,&keep);
    ar_speaker_steps(&all);
    CHECK(held==all && keep==all-1 && !r[0].build && r[0].undo);
}

void spfWithoutLimit() {
    GprSpfProbe p;
    gpr_spf_init(&p,GPR_PORT_APM,0);
    uint8_t q[GPR_HEADER_BYTES];
    for(unsigned i=0;i<1000;++i) {
        CHECK(gpr_spf_next(&p,q));
        CHECK(gpr_spf_timeout(&p)!=SpfDone);
    }
    CHECK(p.state==SpfIdle);
}
}

int main() {
    queueFull();
    linkGenerations();
    unconfirmedCloseThenOpen();
    ampFailureProbesAgain();
    heldClockReleased();
    spfWithoutLimit();
    std::puts("audio recovery: ok");
}
