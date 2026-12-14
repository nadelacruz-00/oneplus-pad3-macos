// SPDX-License-Identifier: GPL-2.0-only
// Origin: yzddmr6/linux-sm8750@923afcd8b90b809a1a2925408b03434fe92df3ce
// drivers/power/supply/erhai_buck.h, with jiffies replaced by milliseconds.
// Domestic project 24926 / 24924, oplus-chg-erhai-common.dtsi. Port of
// oplus_chg_comm.c switch_ffc, ffc_start_work, check_ffc, check_sw_full,
// check_hw_full and check_rechg (OnePlus cc463675855a). Currents use the
// charging-positive convention, temperatures are in 0.1 C.
#pragma once
#include <stdint.h>

namespace erhaipower {
// oplus_chg_comm.c VBAT_COLD_WARM_COMP, used by check_allow_set_fv.
constexpr int cellWarmFvMarginMv = 10;
// oplus_chg_comm.c COUNT_TIMELIMIT is the 4 s sampling period. A sample is
// taken when at least 3.5 s have passed, so that a refresh every 4 s is not
// skipped by a few milliseconds of jitter.
constexpr uint64_t cellPeriodMs = 4000, cellGateMs = 3500;

struct CellSample {
    int mv, ma, temp, soc, cycles;
    bool qualified;
};

struct Cell {
    // The FFC stages follow a charge pump session that ended normally. They
    // come after Full so that the published phase numbers stay as they were.
    enum Phase { Off, Normal, Full, FfcWait, FfcFast, FfcIdle };
    Phase phase = Off;
    bool ffcUsed = false, disable = false, recharged = false, overVoltage = false;
    unsigned step = 0, voltageCount = 0, currentCount = 0;
    unsigned swCount = 0, hwCount = 0, rechargeCount = 0, overCount = 0;
    int tempRegion = 0, ffcRegion = 0, tempBoundary = 0, tempOffset = 0;
    int fvMv = 0, normalFvMv = 0, cutoffMv = 0, cutoffMa = 0, fccMa = 0, rechargeMv = 0;
    int fvDecrement = 0;
    uint64_t nextSample = 0, waitUntil = 0;
    static constexpr uint64_t ffcWaitMs = 15000;

    bool ffc() const { return phase >= FfcWait; }
    // A charge that ended full (oplus_comm_check_battery_status, oplus_comm_check_notify_code): a full in the cold,
    // warm or hot region below 100 % only reached that region's lower float voltage (4130 mV when warm), and the
    // vendor shows it as charging paused for the temperature (NOTIFY_BAT_FULL_PRE_LOW_TEMP, _PRE_HIGH_TEMP), not
    // as a charged battery. Leaving the region, the recharge threshold of the new one restarts the charge.
    bool charged(int soc) const { return phase == Full && ((tempRegion > 0 && tempRegion < 7) || soc >= 100); }
    // stalled()
    bool stallTiming = false, timeLimited = false;
    unsigned stallRetries = 0, rearms = 0;
    // Re-arms since the cell last took current for recoverMs in all (the project's cap counts these), that time and
    // the last sample it was counted at. A stall episode runs from its first re-arm until the cell takes current
    // again; it leaves one strike (episodeBase + 1). rearmWall: the last re-arm on the clock that runs in sleep.
    unsigned stallStrikes = 0, episodeBase = 0;
    bool stallEpisode = false;
    uint64_t recoveredMs = 0, recoveryAt = 0, rearmWall = 0;
    uint64_t stallSince = 0, chargeSince = 0;

    static int ageMv(int cycles) {
        // dec-vol-cc-full-thr / dec-vol-fv-full-mv, including 1200 -> 40.
        return cycles >= 800 ? 40 : cycles >= 400 ? 20 : 0;
    }

    void temperature(int temp) {
        static const int bounds[] = {-100, 0, 50, 120, 160, 350, 450, 530};
        int region, boundary, previousEnum, nextEnum;
        for (region = 0; region < 8; region++) {
            boundary = bounds[region];
            if (tempOffset && region == tempBoundary) boundary += tempOffset;
            if (temp < boundary) break;
        }
        if (region == tempRegion) return;
        // oplus_comm_temp_thr_update: only adjacent transitions get hysteresis.
        tempOffset = 0;
        previousEnum = tempRegion >= 2 ? tempRegion + 1 : tempRegion;
        nextEnum = region >= 2 ? region + 1 : region;
        if (nextEnum + 1 == previousEnum && region < 7 && tempRegion < 8) {
            tempBoundary = region;
            tempOffset = 20;
        } else if (nextEnum == previousEnum + 1 && region > 1) {
            tempBoundary = tempRegion;
            tempOffset = -20;
        }
        tempRegion = region;
        fvDecrement = 0;
    }

    static int ffcRegionOf(int previous, int temp) {
        static const int bounds[] = {120, 210, 350, 440};
        int i, bound;
        for (i = 0; i < 4; i++) {
            bound = bounds[i];
            if (i == previous - 1 && previous > 3) bound -= 20;
            else if (i == previous && previous < 3) bound += 20;
            if (temp < bound) break;
        }
        return i;
    }

    void normalLimits(const CellSample &s) {
        static const int fv[] = {4490, 4490, 4490, 4490, 4490, 4490, 4470, 4130, 4130};
        static const int sw[] = {4440, 4440, 4440, 4440, 4440, 4440, 4420, 4080, 4080};
        static const int recharge[] = {0, 4190, 4290, 4390, 4390, 4390, 4370, 4030, 0};
        const int region = tempRegion, age = ageMv(s.cycles);
        normalFvMv = s.qualified ? fv[region] - age : 3980;
        fvMv = normalFvMv - fvDecrement;
        cutoffMv = s.qualified ? sw[region] - age : 3930;
        cutoffMa = 597;
        rechargeMv = s.qualified ? recharge[region] - age : 3680;
        fccMa = s.qualified ? 0 : 500; // zero releases the FFC FCC vote
        disable = region == 0 || region == 8 || overVoltage;
        // check_allow_set_fv: a warm battery above FV must not be charged
        // against the old higher FV while the PMIC power path is retained.
        if (region >= 7 && s.mv > normalFvMv) disable = true;
    }

    void start(uint64_t now) {
        phase = Normal;
        tempRegion = -1;
        ffcRegion = -1;
        recharged = false;
        nextSample = now;
        chargeSince = now;
        timeLimited = false;
    }

    // A pump session ended normally. The output stays off until the FFC
    // wait ends (FASTCHG_VOTER until ffc_start_work); FFC runs once per
    // attachment.
    void pumpDone(uint64_t now) {
        phase = ffcUsed ? Normal : FfcWait;
        ffcUsed = true;
        recharged = false;
        disable = phase == FfcWait;
        step = voltageCount = currentCount = 0;
        swCount = hwCount = rechargeCount = 0;
        ffcRegion = -1;
        waitUntil = now + ffcWaitMs;
        nextSample = now;
    }

    void update(const CellSample &s, uint64_t now) {
        int hwMv, overMv;
        if (now < nextSample) return;
        nextSample = now + cellGateMs;
        temperature(s.temp);
        ffcRegion = ffcRegionOf(ffcRegion, s.temp);
        // common.dtsi vbatt-ov-thr-mv; check_vbatt_is_good has 200 mV recovery.
        if (s.mv >= 4600) overVoltage = true;
        else if (s.mv < 4400) overVoltage = false;
        normalLimits(s);
        if (phase == FfcWait) {
            disable = true;
            if (now < waitUntil) {
                if (waitUntil < nextSample) nextSample = waitUntil;
                return;
            }
            if (s.soc == 100 && s.mv >= 4485) {
                phase = Full; // full_pre_ffc_judge
            } else if (s.qualified && ffcRegion >= 1 && ffcRegion <= 3 && !overVoltage) {
                phase = FfcFast;
                disable = false;
            } else {
                phase = Normal;
                normalLimits(s);
            }
            goto limits;
        }
        if (phase == FfcFast) {
            if (!s.qualified || ffcRegion < 1 || ffcRegion > 3 || overVoltage) {
                phase = s.soc >= 100 ? Normal : FfcIdle;
                if (s.soc >= 100) currentCount = 0;
                goto limits;
            }
            // The vendor accumulates voltage hits, but current hits are consecutive.
            if (s.mv >= 4540 - ageMv(s.cycles)) voltageCount++;
            if ((s.ma < 0 ? -s.ma : s.ma) < (step ? 900 : 1300)) currentCount++;
            else currentCount = 0;
            if (voltageCount >= 4 || currentCount >= 2) {
                step++;
                voltageCount = currentCount = 0;
                if (step >= 2) phase = s.soc >= 100 ? Normal : FfcIdle;
            }
            goto limits;
        }
        if (phase == FfcIdle) {
            if (++currentCount >= 12) {
                phase = Normal;
                currentCount = 0;
            }
            goto limits;
        }
        if (phase == Full) {
            if (!disable && s.mv <= rechargeMv) rechargeCount++;
            else rechargeCount = 0;
            if (rechargeCount > 5) {
                phase = Normal;
                swCount = hwCount = rechargeCount = 0;
                recharged = true;
                // check_rechg restarts the charge timeout.
                chargeSince = now;
                timeLimited = false;
            }
            goto limits;
        }
        if (disable) goto limits;
        hwMv = normalFvMv + 18;
        hwCount = s.mv > hwMv ? hwCount + 1 : 0;
        if (s.mv > cutoffMv && s.ma <= cutoffMa) swCount++;
        else swCount = 0;
        if (hwCount > 4 || swCount > unsigned(s.ma > 0 ? 5 : 10)) {
            phase = Full;
            fvDecrement = 0;
        }
        // check_fv_over: VFLOAT_OVER_NUM=2, reduce by sw-over-fv-dec-mv.
        overMv = s.qualified ? normalFvMv + 10 : 3990;
        overCount = s.mv > overMv ? overCount + 1 : 0;
        if (overCount > 2 && phase != Full) {
            fvDecrement += 8;
            overCount = 0;
        }
    limits:
        if (phase == Full) ffcUsed = true;
        fvMv = normalFvMv - fvDecrement;
        if (phase == FfcFast) {
            fvMv = 4630;
            fccMa = step ? 1000 : 1500;
            cutoffMv = 4540 - ageMv(s.cycles);
            cutoffMa = step ? 900 : 1300;
        } else if (phase == FfcIdle || phase == Full) {
            disable = true;
        }
    }

    // qcom_battmgr_buck_tick's failure path: a missing sample breaks the runs.
    void breakCounts() { swCount = hwCount = rechargeCount = 0; }

    // A charge the AP still wants can be ended by the charger firmware's own
    // timers: the ADSP battery manager's ChargeTimeoutTimer (7.8 h in the
    // signed adsp_dtb) and the PMIC fast-charge safety timer it programs. AP
    // reboots do not restart them; a charge-enable cycle restarts charging.
    // Re-apply the AP decision once the cell has taken no current for two
    // firmware charging heartbeats (30 s each) while charging is wanted below
    // the full threshold and inside the firmware JEITA window (0..55 C,
    // regions 2..7). Repeated cycles in one stall back off up to 16 minutes.
    // With a cap (limits::stallRearmsFor), a re-arm is due only while the
    // strikes are below it, or once timeoutMs passed since the last re-arm on
    // the clock that runs in sleep (wall): the ADSP timer runs while the AP
    // sleeps, and if the re-arm restarted it (assumed, not verified), no
    // timer stop can come sooner. Either way a stop waits at most timeoutMs.
    // A continuous stop that a re-arm does not end is re-armed cap times,
    // then once per timeoutMs. The stall is still timed while capped.
    static constexpr int stallMa = 50;
    static constexpr uint64_t stallMs = 60000;
    static constexpr unsigned stallMaxShift = 4;
    // adsp_dtb /sw/core/pmic/battman/platform_cfg chg-done-timer-ms = <0x1ac7780>.
    static constexpr uint64_t timeoutMs = 28080000;

    bool stalled(const CellSample &s, bool enabled, uint64_t now, unsigned cap, uint64_t wall) {
        const unsigned shift = stallRetries < stallMaxShift ? stallRetries : stallMaxShift;
        if (!enabled || disable || timeLimited || (phase != Normal && phase != FfcFast) ||
            tempRegion < 2 || tempRegion > 7 || s.mv >= cutoffMv || s.ma > stallMa) {
            stallTiming = false;
            stallRetries = 0;
            return false;
        }
        if (!stallTiming) {
            stallTiming = true;
            stallSince = now;
            return false;
        }
        if (now < stallSince + (stallMs << shift)) return false;
        if (cap && stallStrikes >= cap && wall < rearmWall + timeoutMs) return false;
        stallTiming = false;
        stallRetries++;
        rearms++;
        if (!stallEpisode) { stallEpisode = true; episodeBase = stallStrikes; }
        stallStrikes++;
        rearmWall = wall;
        recoveredMs = 0;
        return true;
    }

    // A re-arm counts against the cap until the cell took more than stallMa for recoverMs in all since the last
    // re-arm: a stall under load that recovered, or a timer stop that the re-arm ended, gives its strike back, also
    // when the load dips the current between samples. Only sampled charge current counts (each sample at most
    // recoverStepMs, so the time of a pump session or a gap between samples does not); a hold, a stop or a
    // temperature region outside 2..7 adds nothing. The first sample with charge current ends a stall episode: its
    // re-arms leave one strike.
    static constexpr uint64_t recoverMs = 30 * 60000, recoverStepMs = 60000;
    void recovery(const CellSample &s, uint64_t now) {
        const uint64_t step = recoveryAt && now > recoveryAt ? now - recoveryAt : 0;
        recoveryAt = now;
        if (s.ma <= stallMa) return;
        if (stallEpisode) {
            stallEpisode = false;
            if (stallStrikes > episodeBase + 1) stallStrikes = episodeBase + 1;
        }
        recoveredMs += step < recoverStepMs ? step : recoverStepMs;
        if (recoveredMs >= recoverMs) { stallStrikes = 0; recoveredMs = 0; }
    }

    // The vendor AP charger's ceiling on one charge (oplus_chg_comm.c
    // MAH_TO_MAX_CHARGE_TIME: capacity / 250 * 3600 s with
    // oplus,batt_capacity_mah = <12140> from oplus-chg-qbg.dtsi, i.e. 48 h).
    // It runs from plug-in, is not checked while full and restarts at each
    // recharge. True once, when it runs out; charging then stays off until
    // the cable is removed.
    static constexpr unsigned capacityMah = 12140;
    static constexpr uint64_t maxChargeMs = uint64_t(capacityMah / 250 * 3600) * 1000;

    bool chargeTime(uint64_t now) {
        if (timeLimited || phase == Off || phase == Full) return false;
        if (now < chargeSince + maxChargeMs) return false;
        timeLimited = true;
        return true;
    }
};
}
