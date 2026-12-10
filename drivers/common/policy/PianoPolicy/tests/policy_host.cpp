// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host test of PianoPolicy's state machine (Policy.h): every combination of cover x power source x display x Low Power Mode x
// system sleep (absent, on without the cover-open wake, on with it) against the rules; then the sequences IOPMrootDomain,
// PianoThermal and PianoA830 are sent (start, close and open on battery and on power, plugging and unplugging with the cover
// closed, a boot with the cover closed, the PianoKeyboard conflict, the power key, gpio95 with its hold-off, Low Power Mode on and
// off, PianoThermal's passive trip around the shared GPU ceiling, PianoA830's own slot for us (client 1: no arbitration), a missing
// PianoThermal call), the display's messages in place of the 5 s tick (and its fallback), the profile through PianoThermal's
// Governor.h to its CPU caps, and machdep.piano_sleep's parse and its read resolved (EPERM: the boot arguments; ENOENT: absent).
//   c++ -std=c++20 -Wall -Wextra -Werror -I.. policy_host.cpp -o /tmp/policy_host && /tmp/policy_host
#include "Policy.h"
#include "../../PianoThermal/Governor.h"   // PianoThermal's profile modes and caps: the end-to-end check of 5.2
#include <cstdio>
#include <cstring>
#include <string>

using namespace pianopolicy;
static int failures, checks;
#define CHECK(c) do { ++checks; if (!(c)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)

// The actions as one string: "root:kIOPMEnableClamshell user gpu:342000 profile:1", in order.
static std::string str(const Actions &a)
{
  std::string s;
  for (unsigned i = 0; i < a.n; ++i) {
    if (!s.empty()) s += ' ';
    const Action &x = a.a[i];
    switch (x.kind) {
      case Kind::root: s += std::string("root:") + rootName(x.value); break;
      case Kind::userActive: s += "user"; break;
      case Kind::thermalProfile: s += "profile:" + std::to_string(x.value); break;
      case Kind::gpuCeiling: s += "gpu:" + std::to_string(x.value) + (x.client ? "@" + std::to_string(x.client) : ""); break;
    }
  }
  return s;
}

static Config actLid()
{
  Config c;
  c.act = true;
  c.lid = true;
  return c;
}
static Inputs base()
{
  Inputs in;
  in.lid = Lid::open;
  in.attached = true;
  in.power = Power::battery;
  in.screen = Screen::on;
  in.sleepOn = true;
  in.wakeMask = kWakePowerKey | kWakeLid | kWakeKeyboard;
  in.thermal = Thermal::normal;
  return in;
}
// A step whose profile and GPU calls all succeed (the shell's answers), returning what was sent.
static std::string run(Engine &e, const Inputs &in, uint64_t now = 0)
{
  const Actions a = e.step(in, now);
  for (unsigned i = 0; i < a.n; ++i) {
    if (a.a[i].kind == Kind::thermalProfile) e.profileDone(a.a[i].value, Result::taken);
    if (a.a[i].kind == Kind::gpuCeiling) e.gpuDone(a.a[i].value, Result::taken, in.thermal, a.a[i].client);
  }
  return str(a);
}

// ------------------------------------------------------------------------------------------------------------- the table
static void table()
{
  const Lid lids[] = {Lid::unknown, Lid::open, Lid::closed};
  const Power powers[] = {Power::unknown, Power::battery, Power::external};
  const Screen screens[] = {Screen::unknown, Screen::on, Screen::off};
  for (int lidOn = 0; lidOn < 2; ++lidOn)
    for (Lid lid : lids)
      for (Power power : powers)
        for (Screen screen : screens)
          for (int lpm = 0; lpm < 2; ++lpm)
            for (int sleep = 0; sleep < 3; ++sleep)
              for (int seen = 0; seen < 2; ++seen)
                for (int attached = 0; attached < 2; ++attached)
                  for (int gpuNeeded = 0; gpuNeeded < 2; ++gpuNeeded) {
                    Config c = actLid();
                    c.lid = lidOn;
                    c.gpuNeeded = gpuNeeded;
                    Inputs in;
                    in.lid = lid;
                    in.power = power;
                    in.screen = screen;
                    in.lpm = lpm;
                    in.attached = attached;
                    in.sleepOn = sleep > 0;
                    in.wakeMask = kWakePowerKey | kWakeKeyboard | (sleep == 2 ? kWakeLid : 0);
                    const View v = view(c, in, seen);
                    // The cover: acted on only with the opt-in and a hall reading; sleeps only on battery with sleep, the
                    // cover-open wake and the cover seen open; every other case locks only.
                    if (!lidOn || lid == Lid::unknown) CHECK(v.close == Close::none);
                    else if (power == Power::battery && sleep == 2 && seen) CHECK(v.close == Close::sleep);
                    else CHECK(v.close == Close::lock);
                    CHECK(*v.closeWhy);
                    // The profile: Power Saver with Low Power Mode or off external power, Balanced on it without.
                    CHECK(v.profile == ((lpm || power != Power::external) ? Profile::saver : Profile::balanced));
                    CHECK(v.gpuKhz == (v.profile == Profile::saver && gpuNeeded ? 342000u : 0u));
                    // gpio95: only with the display off, the cover open and attached; the latch for a suspend only with the cover
                    // open and attached, system sleep on and its bit 16.
                    CHECK(v.keyboardWake == (screen == Screen::off && lid == Lid::open && attached));
                    CHECK(v.keyboardLatch == (lid == Lid::open && attached && sleep > 0));
                    // The power key: sleep with the display on or unknown, a display wake with it off, macOS's without sleep.
                    Engine e(c);
                    Actions out;
                    const char *why = "";
                    const Key k = e.powerKey(in, 200, out, &why);
                    if (!in.sleepOn) CHECK(k == Key::passThrough && out.n == 0);
                    else if (screen == Screen::off) CHECK(k == Key::wakeDisplay && str(out) == "user");
                    else CHECK(k == Key::sleep && str(out) == "root:kIOPMSleepNow");
                    Actions longPress;
                    CHECK(e.powerKey(in, 1500, longPress, &why) == Key::passThrough && longPress.n == 0);
                    // A first step never sleeps the system at once: no Enable together with a Closed unless the cover was open.
                    const std::string first = run(e, in);
                    if (lid == Lid::closed) CHECK(first.find("kIOPMEnableClamshell") == std::string::npos);
                  }
  // No keyboard wake, no latch without the cover's attach bit; none with the feature off.
  Config c = actLid();
  c.keyboard = false;
  Inputs in = base();
  in.screen = Screen::off;
  CHECK(!view(c, in, true).keyboardWake);
}

// ------------------------------------------------------------------------------------------------------------- sequences
static void coverOnBattery()
{
  Engine e(actLid());
  Inputs in = base();
  // Start, cover open, on battery: the AC adaptor gone, then clamshell sleep allowed, then the state.
  CHECK(run(e, in) == "root:kIOPMSetACAdaptorConnected (none) root:kIOPMEnableClamshell root:kIOPMClamshellOpened");
  CHECK(run(e, in) == "");
  // Close: IOPMrootDomain sleeps (clamshell sleep allowed).
  in.lid = Lid::closed;
  CHECK(run(e, in) == "root:kIOPMClamshellClosed");
  // Open after the wake: the state and a user-active request.
  in.lid = Lid::open;
  CHECK(run(e, in) == "root:kIOPMClamshellOpened user");
  // Plug in with the cover open: clamshell sleep refused before the adaptor shows.
  in.power = Power::external;
  CHECK(run(e, in) == "root:kIOPMDisableClamshell root:kIOPMSetACAdaptorConnected (connected)");
  // Close on power: the state only (lock, no sleep).
  in.lid = Lid::closed;
  CHECK(run(e, in) == "root:kIOPMClamshellClosed");
  CHECK(view(e.config(), in, e.seenOpen()).close == Close::lock);
  // Unplug with the cover closed: the adaptor gone, then clamshell sleep allowed: IOPMrootDomain re-evaluates and sleeps.
  in.power = Power::battery;
  CHECK(run(e, in) == "root:kIOPMSetACAdaptorConnected (none) root:kIOPMEnableClamshell");
  // Plug in while closed (a USB-C wake): refused first.
  in.power = Power::external;
  CHECK(run(e, in) == "root:kIOPMDisableClamshell root:kIOPMSetACAdaptorConnected (connected)");
  // The power source disappears: nothing about the adaptor; clamshell sleep refused (it already is).
  in.power = Power::unknown;
  CHECK(run(e, in) == "");
}

static void bootClosed()
{
  // A boot with the cover closed on battery: lock only until the cover has been open once.
  Engine e(actLid());
  Inputs in = base();
  in.lid = Lid::closed;
  CHECK(run(e, in) == "root:kIOPMDisableClamshell root:kIOPMSetACAdaptorConnected (none) root:kIOPMClamshellClosed");
  in.lid = Lid::open;
  CHECK(run(e, in) == "root:kIOPMClamshellOpened user root:kIOPMEnableClamshell");
  in.lid = Lid::closed;
  CHECK(run(e, in) == "root:kIOPMClamshellClosed");
}

static void coverRecovery()
{
  Engine e(actLid());
  Inputs in = base();
  in.screen = Screen::on;
  run(e, in);
  in.lid = Lid::closed;
  CHECK(run(e, in) == "root:kIOPMClamshellClosed");
  // An aborted suspend with the cover still closed does not replay the close.
  CHECK(run(e, in) == "");
  in.lid = Lid::unknown;
  CHECK(run(e, in) == "root:kIOPMDisableClamshell");
  in.lid = Lid::open;
  in.screen = Screen::off;
  CHECK(run(e, in) == "root:kIOPMClamshellOpened user root:kIOPMEnableClamshell");
  CHECK(run(e, in) == "");
  const char *why = "";
  Actions a;
  CHECK(e.powerKey(in, kLongPressMs - 1, a, &why) == Key::wakeDisplay && a.n == 1);
  a.n = 0;
  CHECK(e.powerKey(in, kLongPressMs, a, &why) == Key::passThrough && a.n == 0);
  in.screen = Screen::on;
  CHECK(e.powerKey(in, kLongPressMs - 1, a, &why) == Key::sleep && a.n == 1 && a.a[0].value == kSleepNow);

  // Keep clamshell sleep disabled through an unplug while disarmed, then re-arm as the cover opens.
  in.power = Power::external;
  in.lid = Lid::closed;
  CHECK(run(e, in) == "root:kIOPMDisableClamshell root:kIOPMSetACAdaptorConnected (connected) root:kIOPMClamshellClosed");
  in.lidSleepArmed = false;
  in.power = Power::battery;
  CHECK(run(e, in) == "root:kIOPMSetACAdaptorConnected (none)");
  in.lidSleepArmed = true;
  in.lid = Lid::open;
  CHECK(run(e, in) == "root:kIOPMClamshellOpened user root:kIOPMEnableClamshell");
  in.lid = Lid::closed;
  CHECK(run(e, in) == "root:kIOPMClamshellClosed");
  in.power = Power::external;
  CHECK(run(e, in) == "root:kIOPMDisableClamshell root:kIOPMSetACAdaptorConnected (connected)");
  in.power = Power::battery;
  in.lid = Lid::open;
  CHECK(run(e, in) == "root:kIOPMClamshellOpened user root:kIOPMSetACAdaptorConnected (none) root:kIOPMEnableClamshell");
}

static void noSleep()
{
  // Without system sleep, or without the cover-open wake, the cover locks only, on battery too.
  for (int which = 0; which < 2; ++which) {
    Engine e(actLid());
    Inputs in = base();
    if (which) in.wakeMask = kWakePowerKey;
    else in.sleepOn = false;
    CHECK(run(e, in) == "root:kIOPMDisableClamshell root:kIOPMSetACAdaptorConnected (none) root:kIOPMClamshellOpened");
    in.lid = Lid::closed;
    CHECK(run(e, in) == "root:kIOPMClamshellClosed");
  }
}

static void lidOff()
{
  // piano-policy-lid=0, the PianoKeyboard conflict, no hall: IOPMrootDomain is never told about the cover or the adaptor.
  for (int which = 0; which < 3; ++which) {
    Config c = actLid();
    if (which == 0) c.lid = false;
    if (which == 1) c.lidConflict = true;
    Engine e(c);
    Inputs in = base();
    if (which == 2) in.lid = Lid::unknown;
    CHECK(run(e, in).find("root:") == std::string::npos);
    in.lid = Lid::closed;
    if (which == 2) in.lid = Lid::unknown;
    in.power = Power::external;
    CHECK(run(e, in).find("root:") == std::string::npos);
  }
  // The hall appears later (PianoKeyboard published after PianoPolicy): from then on.
  Engine e(actLid());
  Inputs in = base();
  in.lid = Lid::unknown;
  CHECK(run(e, in) == "");
  in.lid = Lid::open;
  CHECK(run(e, in) == "root:kIOPMSetACAdaptorConnected (none) root:kIOPMEnableClamshell root:kIOPMClamshellOpened");
}

static void keyboard()
{
  Engine e(actLid());
  Inputs in = base();
  run(e, in, 0);
  Actions out;
  const char *why = "";
  // Display on: ignored.
  CHECK(!e.keyboardRise(in, 100, out, &why) && out.n == 0);
  // Display off at t = 1000: within the hold-off, then a wake once.
  in.screen = Screen::off;
  run(e, in, 1000);
  CHECK(!e.keyboardRise(in, 1500, out, &why) && out.n == 0);
  CHECK(e.keyboardRise(in, 2000, out, &why) && str(out) == "user");
  Actions again;
  CHECK(!e.keyboardRise(in, 2500, again, &why) && again.n == 0);
  // Cover closed while off: never.
  in.lid = Lid::closed;
  run(e, in, 3000);
  Actions closed;
  CHECK(!e.keyboardRise(in, 9000, closed, &why) && closed.n == 0);
  // Detached: never.
  in.lid = Lid::open;
  in.attached = false;
  run(e, in, 10000);
  Actions detached;
  CHECK(!e.keyboardRise(in, 20000, detached, &why) && detached.n == 0);
  // Display on, then off again: a new period, a new wake after the hold-off.
  in.attached = true;
  in.screen = Screen::on;
  run(e, in, 21000);
  in.screen = Screen::off;
  run(e, in, 22000);
  Actions next;
  CHECK(e.keyboardRise(in, 23500, next, &why) && str(next) == "user");
  // Display state unknown: never (nothing to time the hold-off by).
  Engine u(actLid());
  Inputs un = base();
  un.screen = Screen::unknown;
  run(u, un, 0);
  Actions unknown;
  CHECK(!u.keyboardRise(un, 99000, unknown, &why) && unknown.n == 0);
  // The tick: while a keyboard wake can come (attached, open, display state known) and the display sends no messages, every 5 s.
  CHECK(e.tickMs(in) == Engine::kTickMs);
  in.displayEvents = true;
  CHECK(e.tickMs(in) == 0);
  CHECK(u.tickMs(un) == 0);
}

// NativeGopDisplay's messages (docs/policy.md 5.6): with them the display is an event and nothing ticks for the keyboard; without
// them (an older KC: no piano-display-power-messages, no message seen) the 5 s tick of before; piano-policy-display-tick=1 forces it.
static void displayEventsTick()
{
  // The capability: the marker, or a message seen.
  CHECK(!displayEvents(false, 0));
  CHECK(displayEvents(true, 0) && displayEvents(false, 1) && displayEvents(true, 7));
  // Every combination: the keyboard's tick only where a keyboard wake could come and the display is not evented.
  const Lid lids[] = {Lid::unknown, Lid::open, Lid::closed};
  const Screen screens[] = {Screen::unknown, Screen::on, Screen::off};
  for (int kbd = 0; kbd < 2; ++kbd)
    for (int forced = 0; forced < 2; ++forced)
      for (Lid lid : lids)
        for (int attached = 0; attached < 2; ++attached)
          for (Screen screen : screens)
            for (int events = 0; events < 2; ++events) {
              Config c = actLid();
              c.keyboard = kbd;
              c.displayTick = forced;
              Engine e(c);
              Inputs in = base();
              in.lid = lid;
              in.attached = attached;
              in.screen = screen;
              in.displayEvents = events;
              run(e, in);
              const bool poll = kbd && attached && lid == Lid::open && screen != Screen::unknown && (forced || !events);
              CHECK((e.tickWhy(in) == Engine::Tick::displayPoll) == poll);
              CHECK(e.tickMs(in) == (poll ? Engine::kTickMs : 0u));
            }
  // Evented: the display goes off at t = 1000 (its message's turn), nothing runs until gpio95 rises: the hold-off is timed from the
  // change itself, exactly.
  Engine e(actLid());
  Inputs in = base();
  in.displayEvents = true;
  run(e, in, 0);
  CHECK(e.tickMs(in) == 0);
  in.screen = Screen::off;
  run(e, in, 1000);
  CHECK(e.tickMs(in) == 0);
  Actions out;
  const char *why = "";
  CHECK(!e.keyboardRise(in, 1999, out, &why) && out.n == 0);
  CHECK(e.keyboardRise(in, 2000, out, &why) && str(out) == "user");
  // Display on again (a message), then off: a new period.
  in.screen = Screen::on;
  run(e, in, 5000);
  in.screen = Screen::off;
  run(e, in, 6000);
  Actions next;
  CHECK(e.keyboardRise(in, 7000, next, &why) && str(next) == "user");
  CHECK(e.tickMs(in) == 0);
  // The fallback (no messages): the old tick while the cover is open and attached, none closed or detached.
  Engine f(actLid());
  Inputs fi = base();
  run(f, fi, 0);
  CHECK(f.tickWhy(fi) == Engine::Tick::displayPoll && f.tickMs(fi) == Engine::kTickMs);
  fi.lid = Lid::closed;
  run(f, fi, 100);
  CHECK(f.tickMs(fi) == 0);
  // A message seen later (an older marker-less display that does message): the tick stops from that turn.
  fi.lid = Lid::open;
  fi.displayEvents = displayEvents(false, 1);
  run(f, fi, 200);
  CHECK(f.tickMs(fi) == 0);
  // The GPU's shared-slot tick is not the display's: it stays with the display evented.
  Config g = actLid();
  g.gpuNeeded = true;
  g.thermalOwnsGpu = true;
  Engine s(g);
  Inputs si = base();
  si.displayEvents = true;
  run(s, si);
  CHECK(s.tickWhy(si) == Engine::Tick::gpuShared && s.tickMs(si) == Engine::kTickMs);
  si.gpuClients = 4;   // PianoA830 with slots: no tick at all
  run(s, si);
  CHECK(s.tickWhy(si) == Engine::Tick::none && s.tickMs(si) == 0);
}

static void profile()
{
  Config c = actLid();
  c.gpuNeeded = true;
  Engine e(c);
  Inputs in = base();
  in.power = Power::external;
  // On power without Low Power Mode: Balanced, nothing to send (PianoThermal by the power source, no ceiling at boot).
  std::string s = run(e, in);
  CHECK(s.find("profile:") == std::string::npos && s.find("gpu:") == std::string::npos);
  // Low Power Mode on: Power Saver on power too.
  in.lpm = true;
  CHECK(run(e, in) == "profile:1 gpu:342000");
  // Off again: back to PianoThermal's own choice, no ceiling.
  in.lpm = false;
  CHECK(run(e, in) == "profile:0 gpu:0");
  // On battery: PianoThermal's own choice already is Power Saver; the ceiling.
  in.power = Power::battery;
  s = run(e, in);
  CHECK(s.find("profile:") == std::string::npos && s.find("gpu:342000") != std::string::npos);
  // Without gpuNeeded (PianoA830's own maximum is 342 MHz): no GPU call ever.
  Engine q(actLid());
  Inputs b = base();
  CHECK(run(q, b).find("gpu:") == std::string::npos);
  b.lpm = true;
  CHECK(run(q, b).find("gpu:") == std::string::npos);
  // The profile part off: nothing.
  Config off = actLid();
  off.profile = false;
  off.gpuNeeded = true;
  Engine o(off);
  b.lpm = true;
  s = run(o, b);
  CHECK(s.find("profile:") == std::string::npos && s.find("gpu:") == std::string::npos);
}

static void profileUnsupported()
{
  // PianoThermal without "piano-thermal-profile": asked once, then never again; a missing service is asked again.
  Engine e(actLid());
  Inputs in = base();
  in.power = Power::external;
  in.lpm = true;
  Actions a = e.step(in, 0);
  CHECK(str(a).find("profile:1") != std::string::npos);
  e.profileDone(1, Result::absent);
  a = e.step(in, 0);
  CHECK(str(a).find("profile:1") != std::string::npos);
  e.profileDone(1, Result::unsupported);
  CHECK(e.profileUnsupported());
  in.lpm = false;
  CHECK(str(e.step(in, 0)).find("profile:") == std::string::npos);
}

static void thermalSharedSlot()
{
  Config c = actLid();
  c.gpuNeeded = true;
  c.thermalOwnsGpu = true;
  Engine e(c);
  Inputs in = base();
  CHECK(run(e, in).find("gpu:342000") != std::string::npos);
  CHECK(e.gpuWritten() == 342000);
  CHECK(e.tickMs(in) == Engine::kTickMs);
  // PianoThermal goes passive (its 160 MHz in the slot): not written over, and a change to Balanced does not clear it.
  in.thermal = Thermal::passive;
  CHECK(run(e, in).find("gpu:") == std::string::npos);
  CHECK(e.gpuHeld());
  in.power = Power::external;
  CHECK(run(e, in).find("gpu:") == std::string::npos);
  in.power = Power::battery;
  // Back below passive (PianoThermal cleared the slot): ours again.
  in.thermal = Thermal::warm;
  CHECK(run(e, in).find("gpu:342000") != std::string::npos);
  // The race: passive came between the read and the write: PianoThermal's ceiling put back.
  Engine r(c);
  Inputs ri = base();
  Actions a = r.step(ri, 0);
  CHECK(str(a).find("gpu:342000") != std::string::npos);
  const Actions back = r.gpuDone(342000, Result::taken, Thermal::passive);
  CHECK(str(back) == "gpu:160000");
  r.gpuRestored(160000, Result::taken);
  CHECK(r.gpuHeld() && r.gpuWritten() == 160000);
  ri.thermal = Thermal::passive;
  CHECK(str(r.step(ri, 0)).find("gpu:") == std::string::npos);
  ri.thermal = Thermal::normal;
  CHECK(str(r.step(ri, 0)).find("gpu:342000") != std::string::npos);
  // PianoA830 not there yet: asked again at the next step.
  Engine m(c);
  Inputs mi = base();
  Actions first = m.step(mi, 0);
  CHECK(str(first).find("gpu:342000") != std::string::npos);
  m.gpuDone(342000, Result::absent, Thermal::normal);
  CHECK(str(m.step(mi, 0)).find("gpu:342000") != std::string::npos);
  // Thermal tick without the keyboard: 5 s while our ceiling is in the slot.
  Config nk = c;
  nk.keyboard = false;
  Engine t(nk);
  Inputs ti = base();
  run(t, ti);
  CHECK(t.tickMs(ti) == Engine::kTickMs);
  Config nt = nk;
  nt.thermalOwnsGpu = false;
  Engine t2(nt);
  run(t2, ti);
  CHECK(t2.tickMs(ti) == 0);
}

static void ownGpuSlot()
{
  // PianoA830 with its slots (piano-gpu-ceiling-clients = 4, docs/policy.md 5.3): client 1, nothing of the interim arbitration.
  Config c = actLid();
  c.gpuNeeded = true;
  c.thermalOwnsGpu = true;
  c.keyboard = false;   // the keyboard's own tick out of the way
  Engine e(c);
  Inputs in = base();
  in.gpuClients = 4;
  CHECK(run(e, in) == "root:kIOPMSetACAdaptorConnected (none) root:kIOPMEnableClamshell root:kIOPMClamshellOpened gpu:342000@1");
  CHECK(e.gpuOwnSlot() && e.gpuWritten() == 342000 && !e.gpuHeld());
  CHECK(e.tickMs(in) == 0);   // no 5 s tick for the GPU
  // PianoThermal passive (the shell no longer reads the breadcrumb; even a stale one is ignored): Balanced clears our slot, Power
  // Saver writes it again, never held.
  in.thermal = Thermal::passive;
  in.power = Power::external;
  CHECK(run(e, in).find("gpu:0@1") != std::string::npos && !e.gpuHeld());
  in.power = Power::battery;
  CHECK(run(e, in).find("gpu:342000@1") != std::string::npos && !e.gpuHeld());
  CHECK(e.tickMs(in) == 0);
  // No put-back after a write, whatever the breadcrumb says.
  Engine r(c);
  Inputs ri = base();
  ri.gpuClients = 4;
  Actions a = r.step(ri, 0);
  CHECK(str(a).find("gpu:342000@1") != std::string::npos);
  CHECK(r.gpuDone(342000, Result::taken, Thermal::passive, kGpuClientPolicy).n == 0);
  CHECK(r.gpuWritten() == 342000 && !r.gpuHeld());
  // A PianoA830 with no slots property (or one slot): the shared slot and the old arbitration, param2 null.
  for (uint32_t clients : {0u, 1u}) {
    Engine o(c);
    Inputs oi = base();
    oi.gpuClients = clients;
    CHECK(run(o, oi).find("gpu:342000") != std::string::npos);
    CHECK(run(o, oi).find("@") == std::string::npos);
    CHECK(!o.gpuOwnSlot() && o.tickMs(oi) == Engine::kTickMs);
    oi.thermal = Thermal::passive;
    CHECK(run(o, oi).find("gpu:") == std::string::npos && o.gpuHeld());
  }
  // PianoA830 published between the inputs (no service yet) and the call: the shell found the slots on the service it called and
  // wrote client 1; from then on our own slot (no put-back now, no tick, client 1 for the next writes).
  Engine m(c);
  Inputs mi = base();
  Actions first = m.step(mi, 0);
  CHECK(str(first).find("gpu:342000") != std::string::npos && str(first).find("@") == std::string::npos);
  CHECK(m.gpuDone(342000, Result::taken, Thermal::passive, kGpuClientPolicy).n == 0);
  CHECK(m.gpuOwnSlot() && m.gpuWritten() == 342000 && !m.gpuHeld() && m.tickMs(mi) == 0);
  mi.power = Power::external;
  CHECK(str(m.step(mi, 0)).find("gpu:0@1") != std::string::npos);
  // Seen once, for the boot: an input without the property later does not bring the shared path back.
  Engine l(c);
  Inputs li = base();
  li.gpuClients = 4;
  run(l, li);
  li.gpuClients = 0;
  li.power = Power::external;
  CHECK(run(l, li).find("gpu:0@1") != std::string::npos && l.gpuOwnSlot());
  // Seen before any write (PianoA830 published first, the shared path had held for PianoThermal): the hold is dropped.
  Engine h(c);
  Inputs hi = base();
  hi.thermal = Thermal::passive;
  CHECK(run(h, hi).find("gpu:") == std::string::npos && h.gpuHeld());
  hi.gpuClients = 4;
  CHECK(run(h, hi).find("gpu:342000@1") != std::string::npos && !h.gpuHeld());
  // Not acting (level 1): the same decisions, the client named.
  Config obs = c;
  obs.act = false;
  Engine ob(obs);
  Inputs oi = base();
  oi.gpuClients = 4;
  CHECK(run(ob, oi).find("gpu:342000@1") != std::string::npos);
}

// The power profile reaching PianoThermal's CPU caps (docs/policy.md 5.2): what PianoPolicy sends, through PianoThermal's own
// Governor.h (profilePower, the source the governor is handed), gives the battery caps exactly when PianoPolicy decided Power Saver
// and the external-power caps exactly when it decided Balanced. PianoThermal measures the same ExternalConnected (unknown = battery).
static void profileReachesThermal()
{
  static_assert(kThermalAuto == uint32_t(pianothermal::Profile::bySource) && kThermalSaver == uint32_t(pianothermal::Profile::saver),
                "PianoPolicy's profile modes are PianoThermal's");
  CHECK(pianothermal::profileValid(kThermalAuto) && pianothermal::profileValid(kThermalSaver));
  const Power powers[] = {Power::unknown, Power::battery, Power::external};
  for (int act = 0; act < 2; ++act)
    for (Power start : powers)
      for (Power power : powers)
        for (int lpm0 = 0; lpm0 < 2; ++lpm0)
          for (int lpm = 0; lpm < 2; ++lpm) {
            Config c = actLid();
            c.act = act;
            Engine e(c);
            uint32_t mode = kThermalAuto;   // PianoThermal's at boot
            auto turn = [&](Power p, bool l) {
              Inputs in = base();
              in.power = p;
              in.lpm = l;
              const Actions a = e.step(in, 0);
              for (unsigned i = 0; i < a.n; ++i)
                if (a.a[i].kind == Kind::thermalProfile) {
                  CHECK(pianothermal::profileValid(a.a[i].value));
                  mode = a.a[i].value;
                  e.profileDone(a.a[i].value, Result::taken);
                }
              const pianothermal::PowerSource measured = p == Power::external ? pianothermal::PowerSource::external
                                                       : p == Power::battery ? pianothermal::PowerSource::battery
                                                                             : pianothermal::PowerSource::unknown;
              const pianothermal::PowerSource handed = pianothermal::profilePower(measured, pianothermal::Profile(mode));
              const View v = view(c, in, true);
              // PianoThermal's ceilings: external caps (Balanced) only for an external source; battery and unknown: Power Saver's.
              CHECK((handed == pianothermal::PowerSource::external) == (v.profile == Profile::balanced));
            };
            turn(start, lpm0);
            turn(power, lpm);
          }
  // Without PianoThermal's call (unsupported: piano-cpufreq < 2): never asked again, the caps by the power source.
  Engine u(actLid());
  Inputs in = base();
  in.lpm = true;
  in.power = Power::external;
  Actions a = u.step(in, 0);
  CHECK(str(a).find("profile:1") != std::string::npos);
  u.profileDone(1, Result::unsupported);
  in.lpm = false;
  CHECK(str(u.step(in, 0)).find("profile:") == std::string::npos);
  in.lpm = true;
  CHECK(str(u.step(in, 0)).find("profile:") == std::string::npos);
}

static void observe()
{
  // Level 1: the same decisions (the shell logs them as "would"), the power key always macOS's.
  Config c = actLid();
  c.act = false;
  Engine e(c);
  Inputs in = base();
  CHECK(run(e, in) == "root:kIOPMSetACAdaptorConnected (none) root:kIOPMEnableClamshell root:kIOPMClamshellOpened");
  Actions out;
  const char *why = "";
  CHECK(e.powerKey(in, 100, out, &why) == Key::passThrough && out.n == 0);
}

static void parse()
{
  bool on = false;
  uint32_t mask = 0;
  parseSleep("on; state 1, poll 100 ms, wake mask 0x13, max 0 s; suspends 0 (aborted 0)", &on, &mask);
  CHECK(on && mask == 0x13);
  parseSleep("off; state 1, poll 100 ms, wake mask 0x1, max 0 s", &on, &mask);
  CHECK(!on && mask == 1);
  parseSleep("not built\n", &on, &mask);
  CHECK(!on && mask == 0);
  parseSleep(nullptr, &on, &mask);
  CHECK(!on && mask == 0);
  parseSleep("on; wake mask 0X1f", &on, &mask);
  CHECK(on && mask == 0x1f);
  parseSleep("on; wake mask 0x100000002", &on, &mask);
  CHECK(on && mask == 0);
  parseSleep("on; wake mask 0x2unexpected", &on, &mask);
  CHECK(on && mask == 0);
}

// machdep.piano_sleep's read resolved (2026-11-12, queue5 P10: every 0062-0064 kernel answered EPERM, the OID without CTLFLAG_KERN,
// and PianoPolicy took it for "absent": no sleep on close).
static void resolve()
{
  bool on = true;
  uint32_t mask = 99;
  // The kernel's string wins over the boot arguments.
  CHECK(resolveSleep(0, "on; state 1, poll 100 ms, wake mask 0x3, max 0 s", 0, 0x13, &on, &mask) == SleepSource::kernel);
  CHECK(on && mask == 0x3);
  CHECK(resolveSleep(0, "off; state 1, poll 100 ms, wake mask 0x1, max 0 s", 1, 0x13, &on, &mask) == SleepSource::kernel);
  CHECK(!on && mask == 1);
  // EPERM: the OID exists; the state is the kernel's rule from the boot arguments.
  CHECK(resolveSleep(kErrPerm, "", 1, 0x13, &on, &mask) == SleepSource::bootArgs);
  CHECK(on && mask == 0x13);
  CHECK(resolveSleep(kErrPerm, "", 1, kWakePowerKey, &on, &mask) == SleepSource::bootArgs);   // piano-sleep-wake not given
  CHECK(on && mask == kWakePowerKey);
  CHECK(resolveSleep(kErrPerm, "", 0, 0x13, &on, &mask) == SleepSource::bootArgs);           // no piano-sleep: off, 0062's mask
  CHECK(!on && mask == kWakePowerKey);
  CHECK(resolveSleep(kErrPerm, "", 2, 0x13, &on, &mask) == SleepSource::bootArgs);           // 0062 takes only piano-sleep=1
  CHECK(!on);
  // ENOENT: a kernel before 0062. Anything else: unreadable. Neither is a system sleep, whatever the boot arguments say.
  on = true;
  CHECK(resolveSleep(kErrNoEnt, "", 1, 0x13, &on, &mask) == SleepSource::absent);
  CHECK(!on && mask == 0);
  on = true;
  CHECK(resolveSleep(22, "", 1, 0x13, &on, &mask) == SleepSource::unreadable);
  CHECK(!on && mask == 0);
  // The tablet's case end to end: the cover-open wake is armed by the boot arguments, so closing on battery sleeps.
  Config c;
  c.act = true;
  c.lid = true;
  Inputs in;
  in.lid = Lid::closed;
  in.attached = true;
  in.power = Power::battery;
  in.screen = Screen::on;
  CHECK(resolveSleep(kErrPerm, "", 1, kWakePowerKey | kWakeLid, &in.sleepOn, &in.wakeMask) == SleepSource::bootArgs);
  CHECK(view(c, in, true).close == Close::sleep);
  CHECK(resolveSleep(kErrNoEnt, "", 1, kWakePowerKey | kWakeLid, &in.sleepOn, &in.wakeMask) == SleepSource::absent);
  CHECK(view(c, in, true).close == Close::lock);
}

static void acDemandSleep()
{
  Config c = actLid(); c.profile = false; c.lidSleepAC = true;
  for (Power power : {Power::unknown, Power::battery, Power::external})
    for (bool on : {false, true}) for (bool wake : {false, true}) for (bool seen : {false, true}) {
      Inputs in = base(); in.power = power; in.sleepOn = on; in.wakeMask = wake ? kWakeLid : 0;
      CHECK((view(c, in, seen).close == Close::sleep) == (power != Power::unknown && on && wake && seen));
    }
  Engine e(c); Inputs in = base(); in.power = Power::external;
  in.lidSleepArmed=false; CHECK(view(c,in,true).close==Close::lock);
  in.lidSleepArmed=true;
  CHECK(run(e, in).find("kIOPMSleepNow") == std::string::npos);
  in.lid = Lid::closed;
  const Actions closeActs = e.step(in, 0);
  const std::string close = str(closeActs);
  CHECK(close.find("kIOPMClamshellClosed") < close.find("kIOPMSleepNow"));
  CHECK(closeActs.n >= 2 && closeActs.a[closeActs.n - 1].kind == Kind::root &&
        closeActs.a[closeActs.n - 1].value == kLidSleepNow);
  CHECK(run(e, in).empty());
  in.lid = Lid::open; run(e, in); in.lid = Lid::closed;
  const Actions reopenCloseActs = e.step(in, 0);
  CHECK(str(reopenCloseActs).find("kIOPMSleepNow") != std::string::npos);
  CHECK(reopenCloseActs.n >= 2 && reopenCloseActs.a[reopenCloseActs.n - 1].kind == Kind::root &&
        reopenCloseActs.a[reopenCloseActs.n - 1].value == kLidSleepNow);
  c.lidConflict = true; Engine conflict(c); in.lid = Lid::open; run(conflict, in); in.lid = Lid::closed;
  CHECK(run(conflict, in).empty());
}

int main()
{
  table();
  acDemandSleep();
  coverOnBattery();
  coverRecovery();
  bootClosed();
  noSleep();
  lidOff();
  keyboard();
  displayEventsTick();
  profile();
  profileUnsupported();
  thermalSharedSlot();
  ownGpuSlot();
  profileReachesThermal();
  observe();
  parse();
  resolve();
  if (failures) {
    std::printf("policy_host: %d of %d checks FAILED\n", failures, checks);
    return 1;
  }
  std::printf("policy_host: all %d checks passed\n", checks);
  return 0;
}
