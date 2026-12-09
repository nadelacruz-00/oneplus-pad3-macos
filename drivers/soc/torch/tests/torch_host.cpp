// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "TorchCore.h"
#include <assert.h>
#include <stdio.h>
using namespace sm8750torch;
struct Fake {
    uint8_t reg[256] = {}; unsigned writes=0, reads=0; bool corrupt=false;
    static bool read(void *p, uint8_t r, uint8_t *v, unsigned n) {
        auto &f=*static_cast<Fake *>(p); ++f.reads;
        memcpy(v,f.reg+r,n); if (f.corrupt && r==kRegItarget0) *v ^= 1;
        return true;
    }
    static bool write(void *p,uint8_t r,uint8_t v) {
        auto &f=*static_cast<Fake *>(p); ++f.writes; f.reg[r]=v; return true;
    }
    Bus bus() { return {this,read,write}; }
};
int main() {
    static_assert(kDefaultLevel==0 && kDefaultOnMa==400 && kHardMaxMa==1000);
    static_assert(kSm8750ChannelMask==0x0f && kPair0Mask==0x09 && kPair1Mask==0x06);
    Fake f; Controller c(f.bus());
    for (unsigned ma=20;ma<=1000;ma+=20) {
        auto r=c.on(itargetForMa(ma),clampForMa(1000));
        assert(r.ok && r.writes==r.readbacks && f.reg[kRegChanEn]==0x0f);
        for(unsigned ch=0;ch<4;++ch) assert(f.reg[kRegItarget0+ch]==ma/20-1);
        assert(maForItarget(itargetForMa(ma))==ma);
    }
    f.corrupt=true; assert(!c.on(19,49).ok); f.corrupt=false;
    auto off=c.off(); assert(off.ok && off.writes==off.readbacks && !f.reg[kRegChanEn]);
    Torch torch(f.bus(),{},1000); Temperatures temp;
    assert(torch.request(1,400,1,temp).lit);
    f.reg[kRegStatus2]=kSts2Otst1;
    assert(!torch.poll(2,temp).lit && !f.reg[kRegChanEn]);
    Fake hot; hot.reg[kRegStatus2]=kSts2Otst2; Torch guarded(hot.bus(),{},1000);
    assert(!guarded.request(1,400,1,temp).lit);
    Fake shorted; shorted.reg[kRegStatus1]=1; Torch fault(shorted.bus(),{},1000);
    assert(!fault.request(1,400,1,temp).lit && !shorted.reg[kRegChanEn]);
    assert(!bootSwitchEnabled(nullptr,"sm8750-torch"));
    puts("four-channel torch: PASS");
}
