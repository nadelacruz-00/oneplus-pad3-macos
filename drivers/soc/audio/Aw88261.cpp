// SPDX-License-Identifier: GPL-2.0-only
// Register sequences adapted from sound/soc/codecs/aw88261.c,
// linux-sm8750 658c139dd9f3f51acd019545febb65f7a7956be2.
// Copyright (c) 2023 awinic Technology CO., LTD
// Original authors: Jimmy Zhang and Weidong Wang.
#include "AmpChip.h"
#include "AwRegisters.h"
#include "AwSysst.h"
#include "AwProfile.h"
namespace erhai {
namespace {
bool force[kAmps];
int signed10(unsigned v) { return (v & 0x1ff) - int(v & 0x200); }
bool preset(unsigned n) {
    unsigned dbg=0;
    for(auto entry:profile[erhai_amps[n].channel]) {
        unsigned value=entry.value;
        switch(entry.reg) {
        case AW88261_VSNTM1_REG: continue;
        case AW88261_SYSCTRL_REG: value|=0x4103; break;
        case AW88261_I2SCTRL3_REG: value &= AW88261_I2STXEN_MASK; break;
        case AW88261_DBGCTRL_REG: dbg=value; break;
        }
        if(!ampWrite(n,entry.reg,value)) return false;
    }
    unsigned hi,lo,vhi,vlo;
    if (!ampRead(n,AW88261_EFRH4_REG,hi)||!ampRead(n,AW88261_EFRL4_REG,lo)||
        !ampRead(n,AW88261_EFRH3_REG,vhi)||!ampRead(n,AW88261_EFRL3_REG,vlo)) return false;
    force[n] = (((dbg&AW88261_OR_VALUE) ? (vhi|vlo) : (vhi&vlo)) & ~AW88261_TEMH_MASK)==0;
    const int i=1000+signed10(hi&lo), v=1000+signed10(vhi&vlo);
    return ampWrite(n,AW88261_VSNTM1_REG,8192*i/v);
}
bool configureTdm(unsigned n) {
    const unsigned ch=erhai_amps[n].channel;
    return ampUpdate(n,AW88261_I2SCTRL2_REG,AW88261_SLOT_NUM_MASK & AW88261_I2S_TX_SLOTVLD_MASK &
            AW88261_I2S_RXL_SLOTVLD_MASK & AW88261_I2S_RXR_SLOTVLD_MASK,
            AW88261_SLOT_NUM_TDM8S_VALUE | ch<<AW88261_I2S_TX_SLOTVLD_START_BIT |
            ch<<AW88261_I2S_RXL_SLOTVLD_START_BIT | ch<<AW88261_I2S_RXR_SLOTVLD_START_BIT) &&
        ampUpdate(n,AW88261_PLLCTRL1_REG,AW88261_CCO_MUX_MASK,AW88261_CCO_MUX_BYPASS_VALUE) &&
        ampUpdate(n,AW88261_I2SCTRL1_REG,AW88261_I2SSR_MASK & AW88261_I2SBCK_MASK & AW88261_I2SFS_MASK & AW88261_I2SMD_MASK,
            AW88261_I2SSR_48KHZ_VALUE|AW88261_I2SBCK_64FS_VALUE|AW88261_I2SFS_32_BITS_VALUE|AW88261_I2SMD_MSB_JUSTIFIED_VALUE) &&
        ampUpdate(n,AW88261_SYSCTRL_REG,AW88261_BCKINV_MASK,AW88261_BCKINV_INVERTED_VALUE);
}
bool boost(unsigned n) {
    if (!force[n]) return true;
    return ampUpdate(n,AW88261_BSTCTRL3_REG,AW88261_FORCE_PWM_MASK,AW88261_FORCE_PWM_FORCEMINUS_PWM_VALUE) &&
        ampUpdate(n,AW88261_BSTCTRL5_REG,AW88261_BST_OS_WIDTH_MASK,AW88261_BST_OS_WIDTH_50NS_VALUE) &&
        ampUpdate(n,AW88261_BSTCTRL6_REG,AW88261_BST_LOOPR_MASK,AW88261_BST_LOOPR_340K_VALUE) &&
        ampUpdate(n,AW88261_BSTCTRL7_REG,AW88261_RSQN_DLY_MASK,AW88261_RSQN_DLY_35NS_VALUE) &&
        ampUpdate(n,AW88261_BSTCTRL8_REG,AW88261_BURST_SSMODE_MASK,AW88261_BURST_SSMODE_FAST_VALUE) &&
        ampUpdate(n,AW88261_BSTCTRL9_REG,AW88261_BST_BURST_MASK,AW88261_BST_BURST_30MA_VALUE);
}
}
extern const AmpChip aw88261 = {
    0x2113, 0x4100, AW88261_I2SCTRL3_REG, AW88261_I2STXEN_ENABLE_VALUE,
    aw88261_ready, aw88261_ready, 10, 0,   // aw88261_dev_check_sysst: 10 reads 2 ms apart
    preset, configureTdm, boost,
};
}
