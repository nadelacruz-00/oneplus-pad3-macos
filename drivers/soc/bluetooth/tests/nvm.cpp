// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "QcaCodec.h"
#include <cassert>
#include <cstdio>
int main(){
    uint8_t frame[32]={};
    // Type 2 with an empty list, or a list ending inside a tag header.
    frame[0]=2;assert(!sm8750bt::patchNvm(frame,4,0x11,0,0).ok);
    for(unsigned n=1;n<12;++n){frame[1]=n;assert(!sm8750bt::patchNvm(frame,4+n,0x11,0,0).ok);}
    frame[1]=12;assert(sm8750bt::patchNvm(frame,16,0x11,0,0).ok);
    // An envelope's declared extent must equal the complete input.
    frame[0]=4;frame[1]=16;frame[4]=2;frame[5]=12;
    assert(sm8750bt::patchNvm(frame,20,0x11,0,0).ok);
    frame[1]=15;assert(!sm8750bt::patchNvm(frame,20,0x11,0,0).ok);
    frame[1]=17;assert(!sm8750bt::patchNvm(frame,20,0x11,0,0).ok);
    puts("NVM empty, truncated tag and envelope bounds PASS");
}
