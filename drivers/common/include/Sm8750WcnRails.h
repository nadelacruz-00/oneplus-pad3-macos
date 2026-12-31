// SPDX-License-Identifier: BSD-2-Clause-Patent
// The WCN7860 PMU's six rails, shared by the chip's two radios, and the lock that orders their power changes: one helper that both
// Sm8750Wifi (WLAN_EN, PCIe0) and Sm8750Bluetooth (BT_EN, the UART) run, so that neither radio's driver withdraws a rail the other
// still needs and a Bluetooth-only boot has rails at all. docs/drivers/bluetooth.md §7.1 is the reference (and §7.2 the change
// Sm8750Wifi makes to use it); this header is its code side.
//
// Why: the PMU is one power unit with two enables (the Ubuntu piano kernel's pwrseq-qcom-wcn.c, wcn7860 entry, behaviour only): the
// six rails, then an enable pin high, then 50 ms before that radio answers; the two enable pins are independent. So the rails stay
// up while either radio runs, come up before either enable pin rises, and only the last user may take them down.
//
// The words (32 bits each, defined by Sm8750Gpu in board/Sm8750Gpu.cpp next to sm8750_scm_owner, as it owns the DRV-2 and GCC vote
// words: Sm8750Gpu links before both radios, whose descriptors name org.erhai.driver.Sm8750Gpu as a library, so the KC resolves
// every import to that one copy; the KC linker merges weak definitions only inside one kext, so a word
// each user defined for itself would split):
//   sm8750_wcn_rails_state   bits 7:0 the owners (SM8750_WCN_WLAN, SM8750_WCN_BT); bits 15:8 the rails whose enable this helper added
//                           (they read disabled before its vote; bit 8 + the rail's index); bit 31 the rails are up (voted and read
//                           back). Changed only with sm8750_wcn_pmu_owner held; read in any context.
//   sm8750_wcn_pmu_owner     0 free, else the holder's tag (Sm8750WcnTagWifi "WIFI", Sm8750WcnTagBt "BTH1").
//
// The protocol (this file implements it; nothing else writes the words):
//   lock    compare-exchange 0 -> tag. A kext already holding it only counts one more hold (its get inside its own enable-pin
//           section); the count is the kext's, under its hold mutex. Waiting sleeps 1 ms a try, is reported at the first wait and
//           every 5 s, and is bounded (bound_ms, default 30 s); past the bound the caller gets Sm8750WcnBusy and does nothing (no take-over: a radio that stays off is the
//           safe outcome).
//   get     under the lock. Rails up (bit 31): every voted rail is read back over SPMI and must read enabled; then the client's bit is
//           added and nothing is sent. Otherwise the vote, the rules of Sm8750Wifi's level 2 (steps 201..203): every rail and the two
//           PHY LDOs read (a voted rail that cannot be read refuses the vote); the six rails in piano's DT supply
//           order, one VRM transaction each: mode NPM, a voltage (the DT minimum, or what the PMIC reports when that is higher and
//           within the DT maximum; no voltage command above the maximum) and the enable; 5 ms; every rail read again: none lower,
//           none that was enabled now disabled, the PHY LDOs (one is the UFS PHY's PLL) never voted; then the reference clock, which
//           stays voted. Success sets bit 31, the
//           added-enable bits and the client's bit; a failure adds no owner bit and, when no owner was there, withdraws the enables
//           this attempt added. Idempotent per client.
//   put     under the lock: the client's bit dropped. When no owner is left and the caller passes SM8750_WCN_RELEASE, the enables this
//           helper added are withdrawn (enable 0 only; mode and voltage stay) and bit 31 cleared; otherwise the rails stay voted
//           (Sm8750Wifi's rule: by default nothing is ever withdrawn). Returns the owners left.
//   owners  the word: owner bits and bit 31. Any context.
//   rules   rails before any enable pin rises; raising an enable pin and every rail change happen with the lock held (lowering one's
//           own pin needs none: it never hurts the other radio); a radio never touches the other's pin; SW_CTRL is read by both.
// A kext serialises its own threads around one Sm8750WcnRails (Sm8750Bluetooth: its bring-up lock); the hold mutex only keeps the
// nesting count consistent.
#ifndef SM8750_WCN_RAILS_H
#define SM8750_WCN_RAILS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    SM8750_WCN_WLAN = 1u << 0,
    SM8750_WCN_BT = 1u << 1,
    SM8750_WCN_CLIENTS = 0xffu,
    SM8750_WCN_RELEASE = 1u << 8,              // put(): when no owner is left, withdraw the enables this helper added
    SM8750_WCN_ADDED_SHIFT = 8,
    SM8750_WCN_ADDED = 0xff00u,
};
#define SM8750_WCN_UP 0x80000000u

enum {
    Sm8750WcnTagWifi = 0x57494649u,            // "WIFI" (Sm8750Wifi's tag in its other lock words too)
    Sm8750WcnTagBt = 0x42544831u,              // "BTH1"
    Sm8750WcnDefaultBoundMs = 30000,
    Sm8750WcnReportMs = 5000,
    Sm8750WcnSettleMs = 5,
};

// Answers: 0, or one of these (Sm8750Wifi's level 2 numbers where they mean the same: its errorName() names them).
enum {
    Sm8750WcnOk = 0,
    Sm8750WcnArgument = -2,
    Sm8750WcnRailRead = -4,                    // a voted rail's PMIC state could not be read
    Sm8750WcnRailVote = -5,                    // a VRM transaction was refused or did not complete
    Sm8750WcnRailDropped = -6,                 // a rail read back lower, or disabled after it was enabled
    Sm8750WcnBusy = -16,                       // the PMU lock stayed held past the bound
};
// Where get/put stopped (Sm8750WcnRails::step; negative where it failed), Sm8750Wifi's numbers for the same steps.
enum { Sm8750WcnStepRead = 201, Sm8750WcnStepVote = 202, Sm8750WcnStepCheck = 203, Sm8750WcnStepVerify = 211,
       Sm8750WcnStepClock = 212, Sm8750WcnStepRelease = 221 };

// The six PMU rails and the PHY's two LDOs, in piano's DT order (wcn7860-pmu's vdd*-supply; the regulators' cmd-db names and the
// DT's voltage ranges): the same facts as package/Sm8750Wifi/WifiHw.h kRails, from the running Ubuntu DT (out/inputs/sm8750-boot.dtb)
// and the Ubuntu kernel's sm8750-xiaomi-piano.dts. `order` 1..6 is the vote order; 0: read only, never voted (vdda-phy is the UFS
// refgen's and USB's, vdda-pll the UFS and DSI PHYs' PLL). PPIDs: SMPS n at page 0x9b + 3 (n - 1); LDO n at 0xc0 + n, else
// 0x40 + n - 1 (the SM8550 page rule Sm8750Wifi's survey found necessary to try), checked by the peripheral's TYPE.
typedef struct Sm8750WcnRail {
    const char *supply, *regulator, *cmd_db;
    uint8_t sid, smps, ldo, order;
    uint16_t min_mv, max_mv;
    uint8_t min_mode;
} Sm8750WcnRail;
enum { SM8750_WCN_RAIL_COUNT = 8, SM8750_WCN_VOTED_RAILS = 6 };
// The PMU's reference clock, RPMH_RF_CLK1 of the stock bt_peach node and of mainline's wcn7860-pmu: a VRM resource with an enable
// only. Without it neither radio answers; whether the boot loader leaves it running differs from board to board.
#define SM8750_WCN_REF_CLOCK "rfclka1"
#include "ErhaiWifiBoard.h"
#define WCN_RAIL(supply, label, resource, sid, smps, ldo, order, lo, hi, mode) \
    {supply, label, resource, sid, smps, ldo, order, lo, hi, mode},
static const Sm8750WcnRail sm8750_wcn_rail_table[SM8750_WCN_RAIL_COUNT] = { ERHAI_WIFI_RAILS(WCN_RAIL) };
#undef WCN_RAIL
static inline uint8_t sm8750_wcn_smps_page(unsigned n) { return (uint8_t)(0x9b + 3 * (n - 1)); }
static inline uint8_t sm8750_wcn_ldo_page(unsigned n) { return (uint8_t)(0xc0 + n); }
static inline uint8_t sm8750_wcn_ldo_page_alt(unsigned n) { return (uint8_t)(0x40 + n - 1); }
static inline int sm8750_wcn_type_is_ldo(uint8_t type) { return type == 0x04; }
static inline int sm8750_wcn_type_is_smps(uint8_t type) { return type == 0x03 || type == 0x1c || type == 0x21 || type == 0x22; }

// A VRM resource: the set point in mV at +0, the enable at +4, the mode at +8 (7 = NPM). Same layout as Sm8750Wifi's VrmCmd.
typedef struct Sm8750WcnVrmCmd { uint32_t reg, value; } Sm8750WcnVrmCmd;
enum { Sm8750WcnVrmVoltage = 0, Sm8750WcnVrmEnable = 4, Sm8750WcnVrmMode = 8, Sm8750WcnVrmModeNpm = 7 };

// What the report hook is told: (event, a, b).
enum {
    Sm8750WcnLockWaiting = 1,                  // a = the holder's tag
    Sm8750WcnLockStillWaiting = 2,             // a = the holder, b = ms waited
    Sm8750WcnLockGot = 3,                      // a = the former holder, b = ms waited
    Sm8750WcnLockBusy = 4,                     // a = the holder, b = ms waited: given up
    Sm8750WcnLockLost = 5,                     // a = the tag found when giving back
    Sm8750WcnLockUnbalanced = 6,
    Sm8750WcnRailsVerified = 10,               // a = the state word after
    Sm8750WcnRailsVoted = 11,                  // a = the state word after, b = the rails voted with a voltage
    Sm8750WcnRailsRevote = 12,                 // a = the rail that did not read back enabled
    Sm8750WcnRailsFailed = 13,                 // a = the step (negative), b = the error
    Sm8750WcnRailsPut = 14,                    // a = the state word after, b = the enables withdrawn (rail bits)
    Sm8750WcnRailsPutUnbalanced = 15,          // a = the client, b = the state word
};

typedef struct Sm8750WcnRailsOps {
    void *context;
    // One RPMh batch of `count` (1..3) commands for the resource called `resource` in cmd-db (a rail or the clock). 0, or negative.
    int (*vrm)(void *context, const char *resource, const Sm8750WcnVrmCmd *cmds, unsigned count);
    // One regulator over the SPMI observer channel (reads only): STATUS1 (0x08), the set point (0x40/0x41, mV), MODE (0x45), EN_CTL
    // (0x46). Exactly Sm8750Wifi's Hw::pmic. 0, or negative.
    int (*pmic)(void *context, uint16_t ppid, uint8_t *status, uint8_t *enable, uint8_t *mode, uint16_t *millivolts);
    // Optional: a peripheral's TYPE (0x04), to find the PPID of a rail the caller left 0. 0, or negative (not in the arbiter's map).
    int (*pmic_type)(void *context, uint16_t ppid, uint8_t *type);
    void (*sleep_ms)(void *context, uint32_t ms);            // blocks (thread context)
    void (*mutex_lock)(void *context);                        // the kext's hold mutex
    void (*mutex_unlock)(void *context);
    void (*report)(void *context, uint32_t event, uint32_t a, uint32_t b);   // optional: one line each
} Sm8750WcnRailsOps;

typedef struct Sm8750WcnRailRecord {
    uint16_t ppid;                            // 0: no regulator found
    int rc;                                   // of its VRM transaction (0: none sent, or done)
    uint8_t read, read_after, status, enable, mode, status_after, enable_after, mode_after;
    uint16_t millivolts, millivolts_after, voted;   // voted: the set point sent (0: none)
    uint8_t sent_enable, kept_voltage, added;
} Sm8750WcnRailRecord;

typedef struct Sm8750WcnRails {
    volatile uint32_t *state;                 // &sm8750_wcn_rails_state (host tests: words of their own)
    volatile uint32_t *lock;                  // &sm8750_wcn_pmu_owner
    uint32_t tag;                             // this kext's: nonzero, its own
    uint32_t bound_ms;                        // 0: Sm8750WcnDefaultBoundMs
    const Sm8750WcnRailsOps *ops;
    uint16_t ppid[SM8750_WCN_RAIL_COUNT];      // the caller's survey; 0: found here with ops->pmic_type
    // The last get/put, as this kext saw it:
    Sm8750WcnRailRecord rail[SM8750_WCN_RAIL_COUNT];
    int step, error;
    unsigned voted, kept;                     // rails sent with / without a voltage
    uint32_t withdrawn;                       // the rail bits a put withdrew
    // Under the hold mutex:
    uint32_t holds;
    uint32_t takes, contended, busy, lost, unbalanced, max_wait_ms;
    // Counts: gets answered by a read-back alone, gets that voted, puts, puts of a client that was not an owner.
    uint32_t verifies, votes, puts, put_unbalanced;
    // Shared DRV clients retain minimum votes. The backend reports which
    // V/E/M commands actually completed after its locked aggregate recheck.
    const uint32_t *retained_vote_fields;
} Sm8750WcnRails;

static inline int sm8750_wcn_valid(const Sm8750WcnRails *r)
{
    return r && r->state && r->lock && r->tag && r->ops && r->ops->vrm && r->ops->pmic && r->ops->sleep_ms && r->ops->mutex_lock &&
           r->ops->mutex_unlock;
}
static inline void sm8750_wcn_report(const Sm8750WcnRails *r, uint32_t event, uint32_t a, uint32_t b)
{
    if (r->ops->report) r->ops->report(r->ops->context, event, a, b);
}
static inline uint32_t sm8750_wcn_load(volatile uint32_t *w) { return __atomic_load_n(w, __ATOMIC_ACQUIRE); }

// The owner bits and bit 31 (the rails are up). Any context.
static inline uint32_t sm8750_wcn_rails_owners(const Sm8750WcnRails *r)
{
    return r && r->state ? sm8750_wcn_load(r->state) & (SM8750_WCN_CLIENTS | SM8750_WCN_UP) : 0;
}

// ------------------------------------------------------------------------------------------------------------- the PMU lock
// take = 1: take (nested holds of this kext only count); 0: give one hold back. 0, Sm8750WcnBusy (past the bound: not taken) or
// Sm8750WcnArgument.
static inline int sm8750_wcn_pmu_lock(Sm8750WcnRails *r, int take)
{
    if (!sm8750_wcn_valid(r)) return Sm8750WcnArgument;
    r->ops->mutex_lock(r->ops->context);
    if (!take) {
        if (!r->holds) {
            r->unbalanced++;
            sm8750_wcn_report(r, Sm8750WcnLockUnbalanced, sm8750_wcn_load(r->lock), 0);
        } else if (!--r->holds) {
            uint32_t expected = r->tag;
            if (!__atomic_compare_exchange_n(r->lock, &expected, 0u, 0, __ATOMIC_RELEASE, __ATOMIC_RELAXED)) {
                r->lost++;
                sm8750_wcn_report(r, Sm8750WcnLockLost, expected, 0);
            }
        }
        r->ops->mutex_unlock(r->ops->context);
        return Sm8750WcnOk;
    }
    if (r->holds) {
        r->holds++;
        r->ops->mutex_unlock(r->ops->context);
        return Sm8750WcnOk;
    }
    const uint32_t bound = r->bound_ms ? r->bound_ms : (uint32_t)Sm8750WcnDefaultBoundMs;
    uint32_t waited = 0, other = 0;
    for (;;) {
        uint32_t expected = 0;
        if (__atomic_compare_exchange_n(r->lock, &expected, r->tag, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) break;
        if (expected == r->tag) break;   // ours already (a hold count lost by a restart of this kext): keep it
        other = expected;
        if (waited >= bound) {
            r->busy++;
            sm8750_wcn_report(r, Sm8750WcnLockBusy, other, waited);
            r->ops->mutex_unlock(r->ops->context);
            return Sm8750WcnBusy;
        }
        if (!waited) {
            r->contended++;
            sm8750_wcn_report(r, Sm8750WcnLockWaiting, other, 0);
        } else if (waited % Sm8750WcnReportMs == 0) {
            sm8750_wcn_report(r, Sm8750WcnLockStillWaiting, other, waited);
        }
        r->ops->sleep_ms(r->ops->context, 1);
        waited++;
    }
    if (waited) sm8750_wcn_report(r, Sm8750WcnLockGot, other, waited);
    if (waited > r->max_wait_ms) r->max_wait_ms = waited;
    r->holds = 1;
    r->takes++;
    r->ops->mutex_unlock(r->ops->context);
    return Sm8750WcnOk;
}

// ------------------------------------------------------------------------------------------------------------- the rails
// The PPID of rail i: the caller's, else found by the page rule when the caller gave ops->pmic_type.
static inline uint16_t sm8750_wcn_rail_ppid(Sm8750WcnRails *r, unsigned i)
{
    const Sm8750WcnRail *t = &sm8750_wcn_rail_table[i];
    uint8_t type = 0;
    if (r->ppid[i] || !r->ops->pmic_type) return r->ppid[i];
    if (t->smps) {
        const uint16_t p = (uint16_t)(t->sid << 8 | sm8750_wcn_smps_page(t->smps));
        if (!r->ops->pmic_type(r->ops->context, p, &type) && sm8750_wcn_type_is_smps(type)) r->ppid[i] = p;
    } else {
        const uint16_t p = (uint16_t)(t->sid << 8 | sm8750_wcn_ldo_page(t->ldo)), q = (uint16_t)(t->sid << 8 | sm8750_wcn_ldo_page_alt(t->ldo));
        if (!r->ops->pmic_type(r->ops->context, p, &type) && sm8750_wcn_type_is_ldo(type)) r->ppid[i] = p;
        else if (!r->ops->pmic_type(r->ops->context, q, &type) && sm8750_wcn_type_is_ldo(type)) r->ppid[i] = q;
    }
    return r->ppid[i];
}

static inline void sm8750_wcn_rail_read(Sm8750WcnRails *r, unsigned i, int after)
{
    Sm8750WcnRailRecord *x = &r->rail[i];
    uint8_t status = 0, enable = 0, mode = 0;
    uint16_t mv = 0;
    x->ppid = sm8750_wcn_rail_ppid(r, i);
    const int ok = x->ppid && !r->ops->pmic(r->ops->context, x->ppid, &status, &enable, &mode, &mv);
    if (after) {
        x->read_after = (uint8_t)ok;
        x->status_after = status;
        x->enable_after = enable;
        x->mode_after = mode;
        x->millivolts_after = mv;
    } else {
        x->read = (uint8_t)ok;
        x->status = status;
        x->enable = enable;
        x->mode = mode;
        x->millivolts = mv;
    }
}

// Every voted rail reads back enabled: the rails another driver (or an earlier get) brought up still hold.
static inline int sm8750_wcn_rails_verify(Sm8750WcnRails *r, unsigned *bad)
{
    for (unsigned i = 0; i < SM8750_WCN_RAIL_COUNT; ++i) {
        sm8750_wcn_rail_read(r, i, 0);
        r->rail[i].read_after = 0;
        if (!sm8750_wcn_rail_table[i].order) continue;
        if (!r->rail[i].read || !(r->rail[i].enable & 0x80u) || r->rail[i].millivolts < sm8750_wcn_rail_table[i].min_mv ||
            r->rail[i].mode < sm8750_wcn_rail_table[i].min_mode) {
            *bad = i;
            return 0;
        }
    }
    return 1;
}

// Withdraws the enable of every rail in `mask` (rail bits); the bits whose transaction went through are returned.
static inline uint32_t sm8750_wcn_rails_withdraw(Sm8750WcnRails *r, uint32_t mask)
{
    uint32_t done = 0;
    for (unsigned i = 0; i < SM8750_WCN_VOTED_RAILS; ++i) {
        if (!(mask & (1u << i))) continue;
        const Sm8750WcnVrmCmd off = {Sm8750WcnVrmEnable, 0};
        r->rail[i].rc = r->ops->vrm(r->ops->context, sm8750_wcn_rail_table[i].cmd_db, &off, 1);
        if (!r->rail[i].rc) done |= 1u << i;
    }
    return done;
}

// Steps 201..203, then the reference clock (never withdrawn). *added gets the rail bits whose enable this vote added. 0, or the error (r->step negative where it failed).
static inline int sm8750_wcn_rails_vote(Sm8750WcnRails *r, uint32_t *added)
{
    *added = 0;
    r->voted = r->kept = 0;
    r->step = Sm8750WcnStepRead;
    for (unsigned i = 0; i < SM8750_WCN_RAIL_COUNT; ++i) {
        Sm8750WcnRailRecord *x = &r->rail[i];
        x->rc = 0;
        x->voted = 0;
        x->sent_enable = x->kept_voltage = x->added = 0;
        x->read_after = 0;
        sm8750_wcn_rail_read(r, i, 0);
    }
    for (unsigned i = 0; i < SM8750_WCN_RAIL_COUNT; ++i)
        if (sm8750_wcn_rail_table[i].order && !r->rail[i].read) {
            r->step = -Sm8750WcnStepRead;
            return r->error = Sm8750WcnRailRead;
        }
    r->step = Sm8750WcnStepVote;
    for (unsigned order = 1; order <= SM8750_WCN_VOTED_RAILS; ++order) {
        unsigned i = 0;
        while (i < SM8750_WCN_RAIL_COUNT && sm8750_wcn_rail_table[i].order != order) ++i;
        if (i == SM8750_WCN_RAIL_COUNT) continue;
        const Sm8750WcnRail *t = &sm8750_wcn_rail_table[i];
        Sm8750WcnRailRecord *x = &r->rail[i];
        const int enabled = (x->enable & 0x80u) != 0;
        const int voltage = x->millivolts < t->min_mv;
        Sm8750WcnVrmCmd cmds[3];
        unsigned n = 0;
        if (x->mode < t->min_mode) {
            cmds[n].reg = Sm8750WcnVrmMode;
            cmds[n++].value = t->min_mode;
        }
        if (voltage) {
            cmds[n].reg = Sm8750WcnVrmVoltage;
            cmds[n++].value = t->min_mv;
        }
        if (!enabled) {
            cmds[n].reg = Sm8750WcnVrmEnable;
            cmds[n++].value = 1;
        }
        x->rc = n ? r->ops->vrm(r->ops->context, t->cmd_db, cmds, n) : 0;
        x->voted = voltage ? t->min_mv : 0;
        x->kept_voltage = (uint8_t)!voltage;
        x->sent_enable = (uint8_t)(!enabled && x->rc == 0);
        x->added = (uint8_t)(x->rc == 0 && x->read && !(x->enable & 0x80u));
        if (r->retained_vote_fields) {
            const uint32_t sent = n && !x->rc ? *r->retained_vote_fields : 0;
            x->sent_enable = (sent & (1u << 1)) != 0;
            x->added = x->sent_enable && !enabled;
            x->voted = (sent & 1u) ? t->min_mv : 0;
            x->kept_voltage = !x->voted;
        }
        if (x->added) *added |= 1u << i;
        if (x->voted) r->voted++;
        else r->kept++;
        if (x->rc) {
            r->step = -Sm8750WcnStepVote;
            return r->error = Sm8750WcnRailVote;
        }
    }
    r->ops->sleep_ms(r->ops->context, Sm8750WcnSettleMs);
    r->step = Sm8750WcnStepCheck;
    for (unsigned i = 0; i < SM8750_WCN_RAIL_COUNT; ++i) sm8750_wcn_rail_read(r, i, 1);
    for (unsigned i = 0; i < SM8750_WCN_RAIL_COUNT; ++i) {
        const Sm8750WcnRailRecord *x = &r->rail[i];
        const Sm8750WcnRail *t = &sm8750_wcn_rail_table[i];
        if (!t->order) continue;
        if (!x->read_after || !(x->enable_after & 0x80u) ||
            x->millivolts_after < t->min_mv || x->mode_after < t->min_mode) {
            r->step = -Sm8750WcnStepCheck;
            return r->error = Sm8750WcnRailDropped;
        }
    }
    r->step = Sm8750WcnStepClock;
    const Sm8750WcnVrmCmd clock = {Sm8750WcnVrmEnable, 1};
    if (r->ops->vrm(r->ops->context, SM8750_WCN_REF_CLOCK, &clock, 1)) {
        r->step = -Sm8750WcnStepClock;
        return r->error = Sm8750WcnRailVote;
    }
    return Sm8750WcnOk;
}

// The client's rails: up, voted or verified, with the client an owner. 0, or an error (nothing of the state changed, no owner bit).
static inline int sm8750_wcn_rails_get(Sm8750WcnRails *r, unsigned client)
{
    if (!sm8750_wcn_valid(r) || !client || (client & ~(unsigned)SM8750_WCN_CLIENTS)) return Sm8750WcnArgument;
    r->step = 0;
    r->error = 0;
    int rc = sm8750_wcn_pmu_lock(r, 1);
    if (rc) {
        r->error = rc;
        return rc;
    }
    uint32_t s = sm8750_wcn_load(r->state);
    if (s & SM8750_WCN_UP) {
        unsigned bad = 0;
        r->step = Sm8750WcnStepVerify;
        if (sm8750_wcn_rails_verify(r, &bad)) {
            // A peer that timed out in put can drop its bit even while we hold the lock.
            s = __atomic_or_fetch(r->state, client, __ATOMIC_ACQ_REL);
            r->verifies++;
            sm8750_wcn_report(r, Sm8750WcnRailsVerified, s, 0);
            sm8750_wcn_pmu_lock(r, 0);
            return Sm8750WcnOk;
        }
        sm8750_wcn_report(r, Sm8750WcnRailsRevote, bad, s);
    }
    uint32_t added = 0;
    rc = sm8750_wcn_rails_vote(r, &added);
    if (rc) {
        // The rails are no longer known to be up. With no owners (and non-retained DRV votes), undo this attempt's enables
        // and keep any failed withdrawals recorded. Otherwise keep all added enables for the last owner's release.
        s = __atomic_and_fetch(r->state, ~SM8750_WCN_UP, __ATOMIC_ACQ_REL);
        if (added && !r->retained_vote_fields && !(s & SM8750_WCN_CLIENTS)) {
            const uint32_t withdrawn = sm8750_wcn_rails_withdraw(r, added);
            added &= ~withdrawn;
            __atomic_fetch_and(r->state, ~(withdrawn << SM8750_WCN_ADDED_SHIFT), __ATOMIC_RELEASE);
        }
        if (added) __atomic_fetch_or(r->state, added << SM8750_WCN_ADDED_SHIFT, __ATOMIC_RELEASE);
        sm8750_wcn_report(r, Sm8750WcnRailsFailed, (uint32_t)r->step, (uint32_t)rc);
        sm8750_wcn_pmu_lock(r, 0);
        return rc;
    }
    s = __atomic_or_fetch(r->state, client | SM8750_WCN_UP | (added << SM8750_WCN_ADDED_SHIFT), __ATOMIC_ACQ_REL);
    r->votes++;
    sm8750_wcn_report(r, Sm8750WcnRailsVoted, s, r->voted);
    sm8750_wcn_pmu_lock(r, 0);
    return Sm8750WcnOk;
}

// Drops the client's ownership (flags: the client's bit, SM8750_WCN_RELEASE). Returns the owners left. Without the lock (busy past
// the bound) only the owner bit is dropped, atomically, and nothing is withdrawn.
static inline unsigned sm8750_wcn_rails_put(Sm8750WcnRails *r, unsigned flags)
{
    const unsigned client = flags & SM8750_WCN_CLIENTS;
    if (!sm8750_wcn_valid(r) || !client) return 0;
    r->withdrawn = 0;
    r->puts++;
    if (sm8750_wcn_pmu_lock(r, 1)) {
        const uint32_t s = __atomic_and_fetch(r->state, ~(uint32_t)client, __ATOMIC_ACQ_REL);
        return s & SM8750_WCN_CLIENTS;
    }
    const uint32_t before = sm8750_wcn_load(r->state);
    if (!(before & client)) {
        r->put_unbalanced++;
        sm8750_wcn_report(r, Sm8750WcnRailsPutUnbalanced, client, before);
    }
    const uint32_t s = sm8750_wcn_load(r->state) & ~(uint32_t)client;
    uint32_t clear = client;
    if (!(s & SM8750_WCN_CLIENTS) && (flags & SM8750_WCN_RELEASE) && (s & SM8750_WCN_ADDED)) {
        r->step = Sm8750WcnStepRelease;
        const uint32_t mask = (s & SM8750_WCN_ADDED) >> SM8750_WCN_ADDED_SHIFT;
        r->withdrawn = sm8750_wcn_rails_withdraw(r, mask);
        // The rails are no longer known to be up: a later get votes again (and finds which ones still are). A withdrawal that did
        // not go through keeps its bit, for the next release.
        if (r->withdrawn)
            clear |= SM8750_WCN_UP | (r->withdrawn << SM8750_WCN_ADDED_SHIFT);
        if (r->withdrawn != mask) r->step = -Sm8750WcnStepRelease;
    }
    const uint32_t after = __atomic_and_fetch(r->state, ~clear, __ATOMIC_ACQ_REL);
    sm8750_wcn_report(r, Sm8750WcnRailsPut, after, r->withdrawn);
    sm8750_wcn_pmu_lock(r, 0);
    return after & SM8750_WCN_CLIENTS;
}

#ifdef __cplusplus
}
#endif

// ----------------------------------------------------------------------------------------------------- the kernel side (C++ kexts)
// A kext defines SM8750_WCN_RAILS_KERNEL before including this file, declares SM8750_WCN_KERNEL_RAILS(name, tag, "Label", vrm, pmic,
// pmic_type) and calls sm8750_wcn_rails_get(&name.rails, ...) and the others on &name.rails. Its vrm/pmic/pmic_type get &name as their
// context (Sm8750Wifi's hwVrm/hwPmic ignore theirs). The hold mutex is an IOLock made on first use; the report hook writes one IOLog
// line per event ("Label: wcn rails ..."). The words are Sm8750Gpu's.
#if defined(SM8750_WCN_RAILS_KERNEL) && defined(__cplusplus)
#include <IOKit/IOLib.h>
#include <libkern/libkern.h>

extern "C" volatile uint32_t sm8750_wcn_rails_state;   // Sm8750Gpu's (board/Sm8750Gpu.cpp)
extern "C" volatile uint32_t sm8750_wcn_pmu_owner;

struct Sm8750WcnKernelRails {
    Sm8750WcnRails rails;
    Sm8750WcnRailsOps ops;
    IOLock *mutex;
    const char *label;
};

static inline IOLock *sm8750_wcn_kernel_mutex(Sm8750WcnKernelRails *k)
{
    IOLock *m = __atomic_load_n(&k->mutex, __ATOMIC_ACQUIRE);
    if (m) return m;
    IOLock *made = IOLockAlloc(), *expected = nullptr;
    if (__atomic_compare_exchange_n(&k->mutex, &expected, made, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return made;
    if (made) IOLockFree(made);
    return expected;
}
static inline Sm8750WcnKernelRails *sm8750_wcn_kernel_of(void *c) { return static_cast<Sm8750WcnKernelRails *>(c); }
static inline void sm8750_wcn_kernel_sleep(void *, uint32_t ms) { IOSleep(ms); }
static inline void sm8750_wcn_kernel_mutex_lock(void *c) { IOLockLock(sm8750_wcn_kernel_mutex(sm8750_wcn_kernel_of(c))); }
static inline void sm8750_wcn_kernel_mutex_unlock(void *c) { IOLockUnlock(sm8750_wcn_kernel_of(c)->mutex); }
static inline void sm8750_wcn_kernel_report(void *c, uint32_t event, uint32_t a, uint32_t b)
{
    const Sm8750WcnKernelRails *k = sm8750_wcn_kernel_of(c);
    char line[200];
    switch (event) {
    case Sm8750WcnLockWaiting: snprintf(line, sizeof line, "PMU lock held by %#x: waiting", a); break;
    case Sm8750WcnLockStillWaiting: snprintf(line, sizeof line, "PMU lock still held by %#x after %u ms", a, b); break;
    case Sm8750WcnLockGot: snprintf(line, sizeof line, "PMU lock free again (it was %#x's), taken after %u ms", a, b); break;
    case Sm8750WcnLockBusy: snprintf(line, sizeof line, "PMU lock held by %#x for %u ms: given up, nothing changed", a, b); break;
    case Sm8750WcnLockLost: snprintf(line, sizeof line, "PMU lock given back, but %#x held it", a); break;
    case Sm8750WcnLockUnbalanced: snprintf(line, sizeof line, "PMU lock given back without a hold (owner %#x)", a); break;
    case Sm8750WcnRailsVerified: snprintf(line, sizeof line, "the six rails were up and read back enabled: owners now %#x", a); break;
    case Sm8750WcnRailsVoted: snprintf(line, sizeof line, "the six rails voted and read back (%u with a voltage): state %#x", b, a); break;
    case Sm8750WcnRailsRevote: snprintf(line, sizeof line, "rail %u did not read back enabled (state %#x): voting again", a, b); break;
    case Sm8750WcnRailsFailed: snprintf(line, sizeof line, "the rails FAILED at step %d (error %d): no owner added", (int)a, (int)b); break;
    case Sm8750WcnRailsPut: snprintf(line, sizeof line, "put: state %#x, enables withdrawn %#x", a, b); break;
    default: snprintf(line, sizeof line, "put of %#x, which was not an owner (state %#x)", a, b); break;
    }
    IOLog("%s: wcn rails (ours %#x): %s\n", k->label, k->rails.tag, line);
}
#define SM8750_WCN_KERNEL_RAILS(name, tag, label, vrm, pmic, pmic_type)                                                           \
    Sm8750WcnKernelRails name = {{&sm8750_wcn_rails_state, &sm8750_wcn_pmu_owner, (tag), 0, &name.ops, {}, {}, 0, 0, 0, 0, 0, 0,     \
                                 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, nullptr},                                                                   \
                                {&name, (vrm), (pmic), (pmic_type), sm8750_wcn_kernel_sleep, sm8750_wcn_kernel_mutex_lock,            \
                                 sm8750_wcn_kernel_mutex_unlock, sm8750_wcn_kernel_report},                                         \
                                nullptr, (label)}
#endif

#endif
