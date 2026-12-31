// SPDX-License-Identifier: BSD-2-Clause-Patent
// Who sends the picture to a command-mode panel, and when. The panel keeps the last frame itself; the DPU sends one over DSI:
//   automatic   INTF autorefresh is on, as the boot loader leaves it: the hardware sends the picture at every tearing-effect pulse
//               (TE) of the panel, so whatever the CPU draws into the boot framebuffer shows. No CTL_START.
//   on demand   autorefresh is off: one CTL_START sends one frame at the next TE, and without one nothing is sent.
// A compositor's surface is sent on demand, the boot framebuffer automatically. A frame is over at the pingpong's done interrupt;
// before it there is no other START and no DCS. A frame that is not over in kDoneTimeoutMs goes back to automatic until the display
// next turns on: the picture stays, and flips go on latching at the TE.
//
// The order of the stores is Linux's (drm/msm/disp/dpu1, linux-sm8750 erhai-v1.0.2): dpu_hw_intf.c dpu_hw_intf_disable_autorefresh,
// dpu_encoder_phys_cmd.c, dpu_encoder.c dpu_encoder_kickoff (FLUSH, then START) and dpu_encoder_helper_hw_reset. Linux never turns
// autorefresh on; that and "no CTL_START when using autorefresh" are OnePlus's sde_hw_intf.c sde_hw_intf_setup_autorefresh_config and
// sde_encoder_phys_cmd.c sde_encoder_phys_cmd_trigger_start (OnePlusOSS android_kernel_modules_and_devicetree_oneplus_sm8750 at
// 5660ca564f2f). Portable: Hw is DpuFlip.h's; tests/dpu_command_host.cpp runs it against a model of the link.
#pragma once
#include <stdint.h>
#include "DpuHw.h"

namespace sm8750dpu {
namespace command {

// INTF1's tearing-effect block (dpu_hw_intf.c INTF_TEAR_*).
constexpr uint64_t kIntf = kMdp + kIntfBase + kIntfStride;
constexpr uint64_t kTearCheckEn = kIntf + 0x284;     // bit 0: the read pointer below runs
constexpr uint64_t kTearVsync = kIntf + 0x288;       // bit 20 the panel's TE restarts the pointer, bit 19 it counts, 18:0 clocks a line
constexpr uint64_t kTearPointer = kIntf + 0x298;     // the read pointer: 31:16 frames, 15:0 the line the panel shows
constexpr uint64_t kTearIrqLine = kIntf + 0x2a4;     // the line at which the read pointer interrupts
constexpr uint64_t kTearSentLine = kIntf + 0x2b0;    // the write pointer: 15:0 lines sent of this frame, 0 or all of them when idle
constexpr uint64_t kTearAutorefresh = kIntf + 0x2b4; // bit 31 on, 15:0 one frame every so many TEs
constexpr uint32_t kTeConnected = 1u << 20, kTeCounting = 1u << 19, kTeCountMask = 0x7ffff, kAutorefreshOn = 1u << 31;
// Its interrupts (dpu_hw_interrupts.c MDP_INTF_REV_7xxx_INTR_TEAR_*); bit 2 is the read pointer's (dpu_12_0_sm8750.h intr_tear_rd_ptr).
constexpr uint64_t kTearIntrEn = kIntf + 0x800, kTearIntrStatus = kIntf + 0x804, kTearIntrClear = kIntf + 0x808;
constexpr uint32_t kReadPointer = 1u << 2;
// dpu_12_0_sm8750.h: PINGPONG0..3's frame-done bits in INTR, the frame-start bits of CTL0..5 in INTR2.
constexpr uint32_t doneBit(unsigned pingpong) { return 1u << (8 + pingpong); }
constexpr uint32_t kStartBits = 0x1fu << 9 | 1u << 23;
constexpr uint32_t kDoneTimeoutMs = 84;      // dpu_encoder_phys.h KICKOFF_TIMEOUT_MS
constexpr uint32_t kIdlePollMs = 2;          // dpu_kms.h DPU_ENC_MAX_POLL_TIMEOUT_US
constexpr uint32_t kResetTimeoutUs = 2000;   // dpu_hw_ctl.c DPU_REG_RESET_TIMEOUT_US
constexpr uint32_t kVsyncClockHz = 19200000; // sm8750.dtsi DISP_CC_MDSS_VSYNC_CLK, from the 19.2 MHz crystal

// Clocks a line of the read pointer, for a panel at this rate (dpu_encoder_phys_cmd.c dpu_encoder_phys_cmd_tearcheck_config).
constexpr uint32_t teCount(const Mode &m) { return kVsyncClockHz / (modeVtotal(m) * m.hz); }

struct Stats {
  uint64_t starts = 0, lost = 0;
};

template <class Hw>
class Link {
 public:
  constexpr explicit Link(Hw &h) : hw(h) {}

  bool demand = false;
  bool stopped = false;   // DCS has the link, or the display is off
  bool dark = false;      // the display is off
  Stats st;

  bool ready() const { return done != 0; }   // begin() found the link
  uint32_t doneIrq() const { return done; }
  bool sending() const { return __atomic_load_n(&pending, __ATOMIC_ACQUIRE); }

  // The hand-over. Nullptr, or why this is not the link described above (nothing written).
  const char *begin(unsigned ctlIndex)
  {
    const unsigned pingpong = hw.rd(kIntf + kIntfMux) & 0xfu;
    if (ctlIndex >= kCtlCount) return "no CTL";
    if (!(hw.rd(kTearCheckEn) & 1u)) return "INTF1's tear check is off";
    if (pingpong > 3) return "INTF1 is not fed by PINGPONG0..3";
    ctl = ctlIndex;
    done = doneBit(pingpong);
    autorefresh = hw.rd(kTearAutorefresh);
    hw.wr(kTearIrqLine, kPanelHeight + 1);   // dpu_encoder_phys_cmd_tearcheck_config
    hw.note("command mode: ctl%u, pingpong %u, TE %08x, autorefresh %08x%s", ctl, pingpong, hw.rd(kTearVsync), autorefresh,
            autorefresh & kAutorefreshOn ? "" : ": turned on");
    if (!(autorefresh & kAutorefreshOn)) automatic();
    return nullptr;
  }

  // Around a CTL_FLUSH: the link free for it, then the frame. boot: the picture is the boot framebuffer.
  void prepare(bool boot)
  {
    if (stopped) return;
    if (demand) {
      settle();
    } else if (!boot && !failed && quiet()) {
      demand = true;
    }
  }
  void commit(bool boot)
  {
    if (!demand || stopped) return;   // stopped: the flush waits for the frame show() sends
    if (boot) {
      demand = false;
      automatic();
    } else {
      start();
    }
  }

  // The link for DCS: no frame on it from here to resume(). False: a frame does not end, and the picture goes on.
  bool stop()
  {
    if (stopped) return true;
    settle();
    stopped = demand || quiet();
    return stopped;
  }
  void resume()
  {
    if (dark || !stopped) return;
    stopped = false;
    if (!demand) automatic();
  }
  // The display turns on: one whole frame in the panel's memory before the panel shows it, the link still stopped. The panel gives no
  // TE from sleep-in to display-on, and the first frame after a CTL reset waits for none (36 ms on a PJZ110). The reset reaches INTF1
  // only through a START, which a display that was powered off has not had: the first START is that one, and its frame never goes out.
  bool show()
  {
    dark = failed = false;
    hw.wr(ctlReg(kCtlFlush), whole());
    start();
    reset();
    start();
    const bool sent = waitDone();
    if (!sent) giveUp();
    return sent;
  }

  bool overdue() { return sending() && hw.nowUs() - startedUs >= kDoneTimeoutMs * 1000ull; }
  // The frame on its way over, or given up.
  void settle()
  {
    if (demand && !waitDone()) fallBack();
  }
  void fallBack()
  {
    giveUp();
    automatic();
  }
  // dpu_encoder_phys_cmd.c _dpu_encoder_phys_cmd_handle_ppdone_timeout: automatic for good.
  void giveUp()
  {
    ++st.lost;
    hw.note("a frame was not over in %u ms (line %u, flush %08x, %llu frames before it): automatic refresh until the display next turns on",
            kDoneTimeoutMs, hw.rd(kTearSentLine) & 0xffffu, hw.rd(ctlReg(kCtlFlush)), (unsigned long long)(st.starts - 1));
    finished();
    demand = false;
    failed = true;
    reset();
  }

  // A crash, on the crashing CPU with interrupts off: a frame on its way gets its time, then the whole path and automatic.
  void crashWait()
  {
    for (uint32_t us = 0; sending() && us < kDoneTimeoutMs * 1000; us += 100) {
      if (hw.rd(kMdp + kTopIntrStatus) & done) finished();
      else hw.delayUs(100);
    }
  }
  void crashShow()
  {
    hw.wr(ctlReg(kCtlFlush), whole());
    demand = stopped = false;
    finished();
    automatic();
  }

  // The read pointer's line time, for a panel told to run at another rate (sde_hw_intf.c sde_hw_intf_update_tearcheck_vsync_count).
  void setTeCount(uint32_t clocks)
  {
    hw.wr(kTearVsync, hw.rd(kTearVsync) & ~kTeConnected);
    hw.wr(kTearVsync, (clocks & kTeCountMask) | kTeCounting | kTeConnected);
    hw.barrier();
  }
  uint32_t frames() { return hw.rd(kTearPointer) >> 16; }

  void finished() { __atomic_store_n(&pending, false, __ATOMIC_RELEASE); }   // also the interrupt handler's, at the done bit

 private:
  Hw &hw;
  unsigned ctl = 0;
  uint32_t done = 0, autorefresh = 0;
  uint64_t startedUs = 0;
  bool pending = false;   // a START whose done interrupt has not come
  bool failed = false;    // a frame was lost since the display turned on: automatic

  uint64_t ctlReg(uint32_t off) const { return kMdp + kCtlBase + kCtlStride * ctl + off; }

  uint32_t whole() { return armPath(hw, ctl, [this](uint64_t pa, uint32_t v) { hw.wr(pa, v); }); }

  // dpu_encoder_helper_hw_reset. It drops the sub-flush registers and what no frame has taken yet: the next one takes the whole path.
  void reset()
  {
    const uint32_t waiting = hw.rd(ctlReg(kCtlFlush));
    hw.wr(ctlReg(kCtlSwReset), 1);
    hw.barrier();
    for (uint32_t us = 0; (hw.rd(ctlReg(kCtlSwReset)) & 1u) && us < kResetTimeoutUs; us += 50) hw.delayUs(50);
    hw.wr(ctlReg(kCtlFlush), whole() | waiting);
  }
  void automatic()
  {
    hw.barrier();
    hw.wr(kTearAutorefresh, (autorefresh & 0xffffu ? autorefresh & 0xffffu : 1u) | kAutorefreshOn);
    hw.barrier();
  }
  // Autorefresh off and its last frame over. Two idle readings where Linux takes one: by the second, that frame's done interrupt has
  // come too, which would else pass for the next START's.
  bool quiet()
  {
    hw.wr(kTearVsync, hw.rd(kTearVsync) & ~kTeConnected);
    hw.wr(kTearAutorefresh, hw.rd(kTearAutorefresh) & ~kAutorefreshOn);
    hw.barrier();
    unsigned idle = 0;
    for (uint32_t ms = 0; idle < 2 && ms <= kDoneTimeoutMs; ms += kIdlePollMs) {
      hw.sleepMs(kIdlePollMs);
      const uint32_t line = hw.rd(kTearSentLine) & 0xffffu;
      idle = line == 0 || line >= kPanelHeight ? idle + 1 : 0;
    }
    hw.wr(kTearVsync, hw.rd(kTearVsync) | kTeConnected);
    hw.barrier();
    if (idle >= 2) return true;
    hw.note("autorefresh: its last frame was not over in %u ms (line %u): on again", kDoneTimeoutMs, hw.rd(kTearSentLine) & 0xffffu);
    failed = true;
    automatic();
    return false;
  }
  void start()
  {
    hw.wr(kMdp + kTopIntrClear, done);
    ++st.starts;
    startedUs = hw.nowUs();
    __atomic_store_n(&pending, true, __ATOMIC_RELEASE);
    hw.barrier();
    hw.wr(ctlReg(kCtlStart), 1);
    hw.barrier();
  }
  bool waitDone()
  {
    for (;;) {
      hw.vsyncArm();   // first: an interrupt right after the look below already counts
      if (!sending()) return true;
      const uint64_t spent = hw.nowUs() - startedUs;
      const bool late = spent >= kDoneTimeoutMs * 1000ull;
      // At the deadline the status decides, as in dpu_encoder_helper_wait_for_irq: the frame may be over and its interrupt lost.
      if ((late || !hw.irqLive()) && (hw.rd(kMdp + kTopIntrStatus) & done)) {
        if (late) hw.irqMiss();
        hw.wr(kMdp + kTopIntrClear, done);
        finished();
        return true;
      }
      if (late) return false;
      hw.waitVsync(uint32_t(kDoneTimeoutMs * 1000 - spent));
    }
  }
};

}  // namespace command
}  // namespace sm8750dpu
