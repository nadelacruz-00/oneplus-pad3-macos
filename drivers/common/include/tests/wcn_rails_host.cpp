// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host tests of the shared WCN7860 rails helper (package/include/Sm8750WcnRails.h, docs/drivers/bluetooth.md §7.1), two simulated radios
// (Wi-Fi and Bluetooth, each its own Sm8750WcnRails with its own tag and hold mutex) over one pair of words and one model of the PMIC
// and apps DRV-2:
//   - the reference count: the first get votes the six rails (mode NPM, voltage, enable; DT order), the second only reads them back;
//     a put that is not the last changes nothing; the last put keeps the rails unless it asks to release, and a release withdraws only
//     the enables the helper added (a rail another master keeps enabled stays), never a PHY LDO;
//   - the voltage rules (DT minimum, the PMIC's own value when higher within the maximum, no voltage command above it), a rail that
//     cannot be read (refused unless blind), a refused transaction (the attempt's own enables withdrawn when nobody owns the rails,
//     recorded when somebody does), a rail that reads lower afterwards, a rail that dropped while up (voted again), the PPID page rule;
//   - the PMU lock: nesting, waiting and its reports, the bound (busy, nothing changed), a lost and an unbalanced give, an unbalanced
//     put, bad arguments;
//   - real threads: both radios get/put and raise their pins in loops: never two rail transactions at once, never both radios
//     inside their pin sections at once, every put balanced, the words free and ownerless at the end.
//   c++ -std=c++20 -Wall -Wextra -Werror -I.. wcn_rails_host.cpp -o /tmp/wcn_rails_host && /tmp/wcn_rails_host
#include "Sm8750WcnRails.h"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

static int failures;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)

// ------------------------------------------------------------------------------------------------- the PMIC and DRV-2 model
struct Regulator {
  bool present = true;
  uint8_t type = 0;
  bool othersEnable = false;   // another master's vote (or the boot state) keeps it on
  uint16_t othersMv = 0;
  bool appsEnable = false;     // apps DRV-2's vote
  uint16_t appsMv = 0;
  uint8_t mode = 0;
  bool unreadable = false;
  int lowerAfterVote = 0;      // mV the read-back shows below the set point once voted (a rail that sags)
  bool voted = false;
  bool enabled() const { return othersEnable || appsEnable; }
  uint16_t millivolts() const
  {
    const uint16_t mv = appsMv > othersMv ? appsMv : othersMv;
    return uint16_t(voted && lowerAfterVote ? mv - lowerAfterVote : mv);
  }
};

struct Tx {
  uint32_t tag;
  std::string resource;
  std::vector<Sm8750WcnVrmCmd> cmds;
};

struct Model {
  std::mutex m;
  std::map<uint16_t, Regulator> regs;
  std::map<std::string, uint16_t> byName;
  std::vector<Tx> txs;
  unsigned clockVotes = 0;       // the reference clock's enables, kept out of txs
  std::string failOn;            // a VRM transaction for this resource is refused
  std::atomic<int> inside{0};
  std::atomic<int> overlaps{0};
  bool slow = false;             // threads: each transaction takes a little while

  Model()
  {
    for (unsigned i = 0; i < SM8750_WCN_RAIL_COUNT; ++i) {
      const Sm8750WcnRail &t = sm8750_wcn_rail_table[i];
      const uint16_t ppid = uint16_t(t.sid << 8 | (t.smps ? sm8750_wcn_smps_page(t.smps) : sm8750_wcn_ldo_page(t.ldo)));
      Regulator r;
      r.type = t.smps ? 0x21 : 0x04;
      r.othersMv = t.min_mv;
      r.mode = 0;
      regs[ppid] = r;
      byName[t.cmd_db] = ppid;
    }
    // At hand-over: vddaon (smpd4) and vdddig (smpf5) on (other consumers), the PHY LDOs on, the rest off.
    reg("smpd4").othersEnable = true;
    reg("smpd4").othersMv = 880;
    reg("smpd4").mode = Sm8750WcnVrmModeNpm;
    reg("smpf5").othersEnable = true;
    reg("smpf5").othersMv = 880;
    reg("smpf5").mode = Sm8750WcnVrmModeNpm;
    reg("ldof1").othersEnable = true;
    reg("ldog3").othersEnable = true;
  }
  Regulator &reg(const char *name) { return regs[byName[name]]; }
  int vrm(uint32_t tag, const char *resource, const Sm8750WcnVrmCmd *cmds, unsigned count)
  {
    if (inside.fetch_add(1) != 0) overlaps++;
    if (slow) std::this_thread::sleep_for(std::chrono::microseconds(50));
    int rc = 0;
    {
      std::lock_guard<std::mutex> g(m);
      if (!strcmp(resource, SM8750_WCN_REF_CLOCK)) {
        inside--;
        if (failOn == resource || count != 1 || cmds[0].reg != Sm8750WcnVrmEnable || cmds[0].value != 1) return -5;
        clockVotes++;
        return 0;
      }
      txs.push_back({tag, resource, std::vector<Sm8750WcnVrmCmd>(cmds, cmds + count)});
      auto it = byName.find(resource);
      if (it == byName.end() || failOn == resource || !count || count > 3) {
        rc = -5;
      } else {
        Regulator &r = regs[it->second];
        for (unsigned i = 0; i < count; ++i) {
          if (cmds[i].reg == Sm8750WcnVrmMode) r.mode = uint8_t(cmds[i].value);
          if (cmds[i].reg == Sm8750WcnVrmVoltage) r.appsMv = uint16_t(cmds[i].value);
          if (cmds[i].reg == Sm8750WcnVrmEnable) {
            r.appsEnable = cmds[i].value != 0;
            r.voted = r.voted || r.appsEnable;
          }
        }
      }
    }
    inside--;
    return rc;
  }
  int pmic(uint16_t ppid, uint8_t *status, uint8_t *enable, uint8_t *mode, uint16_t *mv)
  {
    std::lock_guard<std::mutex> g(m);
    auto it = regs.find(ppid);
    if (it == regs.end() || !it->second.present || it->second.unreadable) return -5;
    *status = it->second.enabled() ? 0x80 : 0;
    *enable = it->second.enabled() ? 0x80 : 0;
    *mode = it->second.mode;
    *mv = it->second.millivolts();
    return 0;
  }
  int pmicType(uint16_t ppid, uint8_t *type)
  {
    std::lock_guard<std::mutex> g(m);
    auto it = regs.find(ppid);
    if (it == regs.end() || !it->second.present) return -19;
    *type = it->second.type;
    return 0;
  }
  unsigned count(uint32_t tag) const
  {
    unsigned n = 0;
    for (const Tx &t : txs) n += t.tag == tag;
    return n;
  }
};

// ------------------------------------------------------------------------------------------------------------- a radio
struct Event {
  uint32_t event, a, b;
};
struct Radio {
  Model *model;
  std::mutex hold;
  uint32_t slept = 0;
  std::function<void(uint32_t)> onSleep;
  std::vector<Event> events;
  bool threaded = false;
  Sm8750WcnRailsOps ops{};
  Sm8750WcnRails rails{};
  Radio(Model *mo, volatile uint32_t *state, volatile uint32_t *lock, uint32_t tag, bool knowsPpids) : model(mo)
  {
    ops.context = this;
    ops.vrm = [](void *c, const char *res, const Sm8750WcnVrmCmd *cmds, unsigned n) {
      Radio *r = static_cast<Radio *>(c);
      return r->model->vrm(r->rails.tag, res, cmds, n);
    };
    ops.pmic = [](void *c, uint16_t ppid, uint8_t *s, uint8_t *e, uint8_t *m, uint16_t *mv) {
      return static_cast<Radio *>(c)->model->pmic(ppid, s, e, m, mv);
    };
    ops.pmic_type = [](void *c, uint16_t ppid, uint8_t *t) { return static_cast<Radio *>(c)->model->pmicType(ppid, t); };
    ops.sleep_ms = [](void *c, uint32_t ms) {
      Radio *r = static_cast<Radio *>(c);
      r->slept += ms;
      if (r->threaded) std::this_thread::sleep_for(std::chrono::microseconds(20 * ms));
      if (r->onSleep) r->onSleep(r->slept);
    };
    ops.mutex_lock = [](void *c) { static_cast<Radio *>(c)->hold.lock(); };
    ops.mutex_unlock = [](void *c) { static_cast<Radio *>(c)->hold.unlock(); };
    ops.report = [](void *c, uint32_t e, uint32_t a, uint32_t b) {
      Radio *r = static_cast<Radio *>(c);
      if (!r->threaded) r->events.push_back({e, a, b});
    };
    rails.state = state;
    rails.lock = lock;
    rails.tag = tag;
    rails.ops = &ops;
    if (knowsPpids) {   // Sm8750Wifi's way: the PPIDs from its own survey
      for (unsigned i = 0; i < SM8750_WCN_RAIL_COUNT; ++i) {
        const Sm8750WcnRail &t = sm8750_wcn_rail_table[i];
        rails.ppid[i] = uint16_t(t.sid << 8 | (t.smps ? sm8750_wcn_smps_page(t.smps) : sm8750_wcn_ldo_page(t.ldo)));
      }
      ops.pmic_type = nullptr;
    }
  }
  bool saw(uint32_t e) const
  {
    for (const Event &x : events)
      if (x.event == e) return true;
    return false;
  }
};

static unsigned railIndex(const char *cmdDb)
{
  for (unsigned i = 0; i < SM8750_WCN_RAIL_COUNT; ++i)
    if (!strcmp(sm8750_wcn_rail_table[i].cmd_db, cmdDb)) return i;
  return 99;
}

// ------------------------------------------------------------------------------------------------------------- the tests
static void testReferenceCount()
{
  Model m;
  volatile uint32_t state = 0, lock = 0;
  Radio bt(&m, &state, &lock, Sm8750WcnTagBt, false), wifi(&m, &state, &lock, Sm8750WcnTagWifi, true);

  // Bluetooth first: the four off rails are voted in DT order (mode + enable; voltage already >= min_mv),
  // while smpd4 and smpf5 are already enabled at >= min_mv and >= min_mode so no VRM write is needed.
  CHECK(sm8750_wcn_rails_get(&bt.rails, SM8750_WCN_BT) == Sm8750WcnOk);
  CHECK(m.count(Sm8750WcnTagBt) == 4 && m.txs.size() == 4 && m.clockVotes == 1);
  static const char *const kOrder[6] = {"ldof3", "ldof2", "smpd4", "smpf5", "smpi7", "smpg3"};
  static const char *const kVoted[4] = {"ldof3", "ldof2", "smpi7", "smpg3"};
  for (unsigned i = 0; i < 4 && i < m.txs.size(); ++i) {
    const Tx &t = m.txs[i];
    const Sm8750WcnRail &spec = sm8750_wcn_rail_table[railIndex(kVoted[i])];
    CHECK(t.resource == kVoted[i] && t.cmds.size() == 2);
    CHECK(t.cmds[0].reg == Sm8750WcnVrmMode && t.cmds[0].value == spec.min_mode);
    CHECK(t.cmds[1].reg == Sm8750WcnVrmEnable && t.cmds[1].value == 1);
  }
  const uint32_t added = (1u << 0 | 1u << 1 | 1u << 4 | 1u << 5) << SM8750_WCN_ADDED_SHIFT;   // the four that were off
  CHECK(state == (SM8750_WCN_BT | SM8750_WCN_UP | added) && lock == 0);
  CHECK(sm8750_wcn_rails_owners(&bt.rails) == (SM8750_WCN_BT | SM8750_WCN_UP));
  CHECK(bt.rails.voted == 0 && bt.rails.kept == 6 && bt.rails.votes == 1 && bt.saw(Sm8750WcnRailsVoted));
  for (const char *phy : {"ldof1", "ldog3"}) {   // the PHY LDOs: read, never voted
    for (const Tx &t : m.txs) CHECK(t.resource != phy);
    CHECK(bt.rails.rail[railIndex(phy)].read && bt.rails.rail[railIndex(phy)].read_after);
  }
  // Bluetooth again: idempotent, nothing sent.
  CHECK(sm8750_wcn_rails_get(&bt.rails, SM8750_WCN_BT) == Sm8750WcnOk && m.txs.size() == 4 && bt.rails.verifies == 1);

  // Wi-Fi second: a read-back, no transaction, both owners.
  CHECK(sm8750_wcn_rails_get(&wifi.rails, SM8750_WCN_WLAN) == Sm8750WcnOk);
  CHECK(m.txs.size() == 4 && wifi.rails.verifies == 1 && wifi.rails.votes == 0 && wifi.saw(Sm8750WcnRailsVerified));
  CHECK(state == (SM8750_WCN_BT | SM8750_WCN_WLAN | SM8750_WCN_UP | added));

  // Bluetooth leaves asking for a release: Wi-Fi still owns the rails, nothing is withdrawn.
  CHECK(sm8750_wcn_rails_put(&bt.rails, SM8750_WCN_BT | SM8750_WCN_RELEASE) == SM8750_WCN_WLAN);
  CHECK(m.txs.size() == 4 && bt.rails.withdrawn == 0 && state == (SM8750_WCN_WLAN | SM8750_WCN_UP | added));
  // Wi-Fi leaves without a release (its default): the rails stay voted and known up.
  CHECK(sm8750_wcn_rails_put(&wifi.rails, SM8750_WCN_WLAN) == 0);
  CHECK(m.txs.size() == 4 && state == (SM8750_WCN_UP | added));
  for (const char *n : kOrder) CHECK(m.reg(n).enabled());
  // Bluetooth comes back (a wake): the read-back alone.
  CHECK(sm8750_wcn_rails_get(&bt.rails, SM8750_WCN_BT) == Sm8750WcnOk && m.txs.size() == 4);
  // Its last put with a release: only the four enables it added are withdrawn; vddaon/vdddig (other consumers) stay on.
  CHECK(sm8750_wcn_rails_put(&bt.rails, SM8750_WCN_BT | SM8750_WCN_RELEASE) == 0);
  CHECK(m.txs.size() == 8 && bt.rails.withdrawn == (1u << 0 | 1u << 1 | 1u << 4 | 1u << 5) && state == 0);
  for (size_t i = 4; i < m.txs.size(); ++i)
    CHECK(m.txs[i].cmds.size() == 1 && m.txs[i].cmds[0].reg == Sm8750WcnVrmEnable && m.txs[i].cmds[0].value == 0);
  CHECK(!m.reg("ldof3").enabled() && !m.reg("ldof2").enabled() && !m.reg("smpi7").enabled() && !m.reg("smpg3").enabled());
  CHECK(m.reg("smpf5").enabled() && m.reg("smpd4").enabled() && m.reg("ldof1").enabled() && m.reg("ldog3").enabled());
  // A release with nothing added (everything was on already at min_mode) withdraws nothing and keeps the rails known up.
  Model on;
  for (auto &[ppid, r] : on.regs) { r.othersEnable = true; r.mode = Sm8750WcnVrmModeNpm; }
  volatile uint32_t s2 = 0, l2 = 0;
  Radio a(&on, &s2, &l2, Sm8750WcnTagBt, false);
  CHECK(sm8750_wcn_rails_get(&a.rails, SM8750_WCN_BT) == Sm8750WcnOk && s2 == (SM8750_WCN_BT | SM8750_WCN_UP));
  CHECK(on.clockVotes == 1);   // the rails being on already says nothing about the clock
  CHECK(sm8750_wcn_rails_put(&a.rails, SM8750_WCN_BT | SM8750_WCN_RELEASE) == 0 && s2 == SM8750_WCN_UP && on.txs.size() == 0);
  // A put of a client that is not an owner: counted, the owners unchanged.
  CHECK(sm8750_wcn_rails_put(&a.rails, SM8750_WCN_WLAN) == 0 && a.rails.put_unbalanced == 1 && a.saw(Sm8750WcnRailsPutUnbalanced));
}

static void testVoltageRules()
{
  Model m;
  m.reg("smpg3").othersMv = 2100;    // above minimum: no voltage command
  m.reg("smpi7").othersMv = 1330;    // above minimum: no voltage command
  m.reg("ldof3").othersMv = 1700;    // below minimum: voted to 1800 mV
  volatile uint32_t state = 0, lock = 0;
  Radio bt(&m, &state, &lock, Sm8750WcnTagBt, false);
  CHECK(sm8750_wcn_rails_get(&bt.rails, SM8750_WCN_BT) == Sm8750WcnOk);
  CHECK(bt.rails.voted == 1 && bt.rails.kept == 5);
  const unsigned g3 = railIndex("smpg3"), i7 = railIndex("smpi7"), f3 = railIndex("ldof3");
  CHECK(bt.rails.rail[g3].kept_voltage && bt.rails.rail[g3].voted == 0);
  CHECK(bt.rails.rail[i7].kept_voltage && bt.rails.rail[i7].voted == 0);
  CHECK(!bt.rails.rail[f3].kept_voltage && bt.rails.rail[f3].voted == 1800);
  CHECK(m.txs[0].resource == "ldof3" && m.txs[0].cmds.size() == 3);
  CHECK(m.txs[0].cmds[0].reg == Sm8750WcnVrmMode && m.txs[0].cmds[1].reg == Sm8750WcnVrmVoltage && m.txs[0].cmds[1].value == 1800);
}

static void testFaults()
{
  {   // a voted rail that cannot be read: refused, nothing sent
    Model m;
    m.reg("smpd4").unreadable = true;
    volatile uint32_t state = 0, lock = 0;
    Radio bt(&m, &state, &lock, Sm8750WcnTagBt, false);
    CHECK(sm8750_wcn_rails_get(&bt.rails, SM8750_WCN_BT) == Sm8750WcnRailRead && bt.rails.step == -Sm8750WcnStepRead);
    CHECK(m.txs.empty() && state == 0 && lock == 0 && bt.saw(Sm8750WcnRailsFailed));
  }
  {   // a missing PHY LDO is only read: no refusal
    Model m;
    m.reg("ldog3").unreadable = true;
    volatile uint32_t state = 0, lock = 0;
    Radio bt(&m, &state, &lock, Sm8750WcnTagBt, false);
    CHECK(sm8750_wcn_rails_get(&bt.rails, SM8750_WCN_BT) == Sm8750WcnOk);
  }
  {   // a refused transaction with nobody on the rails: the attempt's own enables are withdrawn again
    Model m;
    m.failOn = "smpi7";
    volatile uint32_t state = 0, lock = 0;
    Radio bt(&m, &state, &lock, Sm8750WcnTagBt, false);
    CHECK(sm8750_wcn_rails_get(&bt.rails, SM8750_WCN_BT) == Sm8750WcnRailVote && bt.rails.step == -Sm8750WcnStepVote);
    CHECK(state == 0 && lock == 0);
    CHECK(!m.reg("ldof3").enabled() && !m.reg("ldof2").enabled() && m.reg("smpf5").enabled() && m.reg("smpd4").enabled());
    CHECK(m.txs.size() == 3 + 2);   // two votes (ldof3, ldof2), the refused smpi7, two withdrawals (ldof3, ldof2)
  }
  {   // no reference clock: no radio can answer, so no owner, and the attempt's enables are withdrawn
    Model m;
    m.failOn = SM8750_WCN_REF_CLOCK;
    volatile uint32_t state = 0, lock = 0;
    Radio bt(&m, &state, &lock, Sm8750WcnTagBt, false);
    CHECK(sm8750_wcn_rails_get(&bt.rails, SM8750_WCN_BT) == Sm8750WcnRailVote && bt.rails.step == -Sm8750WcnStepClock);
    CHECK(state == 0 && lock == 0 && !m.reg("ldof3").enabled());
  }
  {   // the read-back is below minimum: dropped
    Model m;
    m.reg("ldof3").lowerAfterVote = 30;
    volatile uint32_t state = 0, lock = 0;
    Radio bt(&m, &state, &lock, Sm8750WcnTagBt, false);
    CHECK(sm8750_wcn_rails_get(&bt.rails, SM8750_WCN_BT) == Sm8750WcnRailDropped && bt.rails.step == -Sm8750WcnStepCheck);
    CHECK(state == 0);
  }
  {   // a failed rollback keeps its enable recorded so a later release can retry it
    Model m;
    m.reg("ldof3").lowerAfterVote = 30;
    volatile uint32_t state = 0, lock = 0;
    Radio bt(&m, &state, &lock, Sm8750WcnTagBt, false);
    bt.onSleep = [&](uint32_t) { m.failOn = "ldof3"; };
    CHECK(sm8750_wcn_rails_get(&bt.rails, SM8750_WCN_BT) == Sm8750WcnRailDropped);
    CHECK(state == (1u << SM8750_WCN_ADDED_SHIFT) && m.reg("ldof3").enabled() && lock == 0);
    m.failOn.clear();
    CHECK(sm8750_wcn_rails_put(&bt.rails, SM8750_WCN_BT | SM8750_WCN_RELEASE) == 0);
    CHECK(state == 0 && !m.reg("ldof3").enabled());
  }
  {   // a rail that dropped while up is voted again; a re-vote that fails with an owner present withdraws nothing
    Model m;
    volatile uint32_t state = 0, lock = 0;
    Radio bt(&m, &state, &lock, Sm8750WcnTagBt, false), wifi(&m, &state, &lock, Sm8750WcnTagWifi, true);
    CHECK(sm8750_wcn_rails_get(&wifi.rails, SM8750_WCN_WLAN) == Sm8750WcnOk && m.txs.size() == 4);
    m.reg("ldof2").appsEnable = false;   // something took apps' vote away
    CHECK(sm8750_wcn_rails_get(&bt.rails, SM8750_WCN_BT) == Sm8750WcnOk && bt.saw(Sm8750WcnRailsRevote) && m.txs.size() == 5);
    CHECK(state == (SM8750_WCN_WLAN | SM8750_WCN_BT | SM8750_WCN_UP | (0x33u << SM8750_WCN_ADDED_SHIFT)));
    m.reg("ldof2").appsEnable = false;
    m.reg("smpi7").appsEnable = false;
    m.failOn = "smpi7";
    CHECK(sm8750_wcn_rails_put(&bt.rails, SM8750_WCN_BT) == SM8750_WCN_WLAN);
    CHECK(sm8750_wcn_rails_get(&bt.rails, SM8750_WCN_BT) == Sm8750WcnRailVote);
    CHECK(state == (SM8750_WCN_WLAN | (0x33u << SM8750_WCN_ADDED_SHIFT)) && m.reg("ldof2").enabled());   // not up, nothing withdrawn
    m.failOn.clear();
    CHECK(sm8750_wcn_rails_get(&bt.rails, SM8750_WCN_BT) == Sm8750WcnOk && (state & SM8750_WCN_UP));
    // A release whose withdrawal is refused keeps that rail's bit for the next one.
    CHECK(sm8750_wcn_rails_put(&wifi.rails, SM8750_WCN_WLAN) == SM8750_WCN_BT);
    m.failOn = "ldof3";
    CHECK(sm8750_wcn_rails_put(&bt.rails, SM8750_WCN_BT | SM8750_WCN_RELEASE) == 0 && bt.rails.step == -Sm8750WcnStepRelease);
    CHECK(state == (0x01u << SM8750_WCN_ADDED_SHIFT) && m.reg("ldof3").enabled() && !m.reg("smpg3").enabled());
  }
  {   // the page rule: an LDO answering on the alternate page, found by its type
    Model m;
    const uint16_t primary = uint16_t(5 << 8 | sm8750_wcn_ldo_page(2)), alternate = uint16_t(5 << 8 | sm8750_wcn_ldo_page_alt(2));
    m.regs[alternate] = m.regs[primary];
    m.regs[primary].present = false;
    m.byName["ldof2"] = alternate;
    volatile uint32_t state = 0, lock = 0;
    Radio bt(&m, &state, &lock, Sm8750WcnTagBt, false);
    CHECK(sm8750_wcn_rails_get(&bt.rails, SM8750_WCN_BT) == Sm8750WcnOk && bt.rails.ppid[railIndex("ldof2")] == alternate);
    CHECK(bt.rails.ppid[railIndex("smpi7")] == uint16_t(8 << 8 | sm8750_wcn_smps_page(7)));
    Model w;   // a peripheral of the wrong kind at the primary page: not taken
    w.regs[uint16_t(6 << 8 | sm8750_wcn_smps_page(3))].type = 0x04;
    Radio c(&w, &state, &lock, Sm8750WcnTagWifi, false);
    state = 0;
    CHECK(sm8750_wcn_rails_get(&c.rails, SM8750_WCN_WLAN) == Sm8750WcnRailRead && c.rails.ppid[railIndex("smpg3")] == 0);
  }
  {   // bad arguments
    volatile uint32_t state = 0, lock = 0;
    Model m;
    Radio bt(&m, &state, &lock, Sm8750WcnTagBt, false);
    CHECK(sm8750_wcn_rails_get(&bt.rails, 0) == Sm8750WcnArgument && sm8750_wcn_rails_get(&bt.rails, 0x100) == Sm8750WcnArgument);
    CHECK(sm8750_wcn_rails_get(nullptr, SM8750_WCN_BT) == Sm8750WcnArgument && sm8750_wcn_pmu_lock(nullptr, 1) == Sm8750WcnArgument);
    bt.rails.tag = 0;
    CHECK(sm8750_wcn_rails_get(&bt.rails, SM8750_WCN_BT) == Sm8750WcnArgument && sm8750_wcn_rails_owners(nullptr) == 0);
  }
}

static void testLock()
{
  Model m;
  volatile uint32_t state = 0, lock = 0;
  Radio bt(&m, &state, &lock, Sm8750WcnTagBt, false);
  // Nesting: the enable-pin section around a get.
  CHECK(sm8750_wcn_pmu_lock(&bt.rails, 1) == Sm8750WcnOk && lock == Sm8750WcnTagBt && bt.rails.holds == 1);
  CHECK(sm8750_wcn_rails_get(&bt.rails, SM8750_WCN_BT) == Sm8750WcnOk && lock == Sm8750WcnTagBt && bt.rails.holds == 1);
  CHECK(sm8750_wcn_pmu_lock(&bt.rails, 0) == Sm8750WcnOk && lock == 0 && bt.rails.holds == 0);
  // Unbalanced give: counted, nothing changes.
  CHECK(sm8750_wcn_pmu_lock(&bt.rails, 0) == Sm8750WcnOk && bt.rails.unbalanced == 1 && bt.saw(Sm8750WcnLockUnbalanced));
  // Held by Wi-Fi: waited for, reported; it gives the lock back after 7 ms.
  lock = Sm8750WcnTagWifi;
  bt.events.clear();
  bt.slept = 0;
  bt.onSleep = [&](uint32_t slept) {
    if (slept == 7) lock = 0;
  };
  CHECK(sm8750_wcn_pmu_lock(&bt.rails, 1) == Sm8750WcnOk && lock == Sm8750WcnTagBt && bt.rails.contended == 1);
  CHECK(bt.events.size() == 2 && bt.events[0].event == Sm8750WcnLockWaiting && bt.events[0].a == Sm8750WcnTagWifi);
  CHECK(bt.events[1].event == Sm8750WcnLockGot && bt.events[1].b == 7 && bt.rails.max_wait_ms == 7);
  sm8750_wcn_pmu_lock(&bt.rails, 0);
  // Held past the bound: busy, the lock not taken, nothing changed (a get answers busy, a put still drops its bit).
  lock = Sm8750WcnTagWifi;
  bt.onSleep = nullptr;
  bt.rails.bound_ms = 12000;
  bt.events.clear();
  const uint32_t before = state;
  CHECK(sm8750_wcn_rails_get(&bt.rails, SM8750_WCN_BT) == Sm8750WcnBusy && lock == Sm8750WcnTagWifi && state == before);
  CHECK(bt.rails.busy == 1 && bt.saw(Sm8750WcnLockBusy) && bt.saw(Sm8750WcnLockStillWaiting) && bt.rails.holds == 0);
  CHECK(sm8750_wcn_rails_put(&bt.rails, SM8750_WCN_BT) == 0 && !(state & SM8750_WCN_BT) && (state & SM8750_WCN_UP));
  // A give that finds another tag (the word was cleared and taken meanwhile): counted as lost, left alone.
  lock = 0;
  CHECK(sm8750_wcn_pmu_lock(&bt.rails, 1) == Sm8750WcnOk);
  lock = Sm8750WcnTagWifi;
  CHECK(sm8750_wcn_pmu_lock(&bt.rails, 0) == Sm8750WcnOk && bt.rails.lost == 1 && lock == Sm8750WcnTagWifi);
}

static void testThreads()
{
  Model m;
  m.slow = true;
  volatile uint32_t state = 0, lock = 0;
  Radio bt(&m, &state, &lock, Sm8750WcnTagBt, false), wifi(&m, &state, &lock, Sm8750WcnTagWifi, true);
  bt.threaded = wifi.threaded = true;
  std::atomic<int> pinInside{0}, pinOverlaps{0}, getFailures{0};
  std::atomic<unsigned> maxOwners{0};
  auto run = [&](Radio &r, unsigned client, unsigned seed) {
    for (unsigned i = 0; i < 150; ++i) {
      // Raise the enable pin: the lock around the get and the pin, as both drivers do.
      if (sm8750_wcn_pmu_lock(&r.rails, 1)) {
        getFailures++;
        continue;
      }
      if (sm8750_wcn_rails_get(&r.rails, client)) getFailures++;
      if (pinInside.fetch_add(1) != 0) pinOverlaps++;
      unsigned owners = sm8750_wcn_rails_owners(&r.rails) & SM8750_WCN_CLIENTS;
      if (owners > maxOwners) maxOwners = owners;
      std::this_thread::sleep_for(std::chrono::microseconds(30));
      pinInside--;
      sm8750_wcn_pmu_lock(&r.rails, 0);
      std::this_thread::sleep_for(std::chrono::microseconds((seed * 7 + i * 13) % 40));
      sm8750_wcn_rails_put(&r.rails, client | ((i + seed) % 3 == 0 ? SM8750_WCN_RELEASE : 0));
    }
  };
  std::thread a([&] { run(bt, SM8750_WCN_BT, 1); }), b([&] { run(wifi, SM8750_WCN_WLAN, 2); });
  a.join();
  b.join();
  CHECK(m.overlaps == 0 && pinOverlaps == 0 && getFailures == 0);
  CHECK((state & SM8750_WCN_CLIENTS) == 0 && lock == 0 && bt.rails.holds == 0 && wifi.rails.holds == 0);
  CHECK(bt.rails.put_unbalanced == 0 && wifi.rails.put_unbalanced == 0 && bt.rails.lost == 0 && wifi.rails.lost == 0);
  CHECK(bt.rails.votes + wifi.rails.votes >= 1 && bt.rails.verifies + wifi.rails.verifies >= 1);
  CHECK(maxOwners != 0);
}

static void testTimedOutPutDuringGet()
{
  Model m;
  volatile uint32_t state = 0, lock = 0;
  Radio bt(&m, &state, &lock, Sm8750WcnTagBt, false), wifi(&m, &state, &lock, Sm8750WcnTagWifi, true);
  CHECK(sm8750_wcn_rails_get(&bt.rails, SM8750_WCN_BT) == Sm8750WcnOk);
  // A dropped rail makes Wi-Fi revote. Bluetooth times out putting its bit while Wi-Fi waits for the rails to settle.
  m.reg("ldof2").appsEnable = false;
  bt.rails.bound_ms = 1;
  wifi.onSleep = [&](uint32_t) {
    CHECK(sm8750_wcn_rails_put(&bt.rails, SM8750_WCN_BT | SM8750_WCN_RELEASE) == 0);
    CHECK(bt.rails.busy == 1 && bt.rails.withdrawn == 0);
  };
  CHECK(sm8750_wcn_rails_get(&wifi.rails, SM8750_WCN_WLAN) == Sm8750WcnOk);
  CHECK((state & SM8750_WCN_CLIENTS) == SM8750_WCN_WLAN);
  CHECK(sm8750_wcn_rails_put(&wifi.rails, SM8750_WCN_WLAN | SM8750_WCN_RELEASE) == 0);
  CHECK(state == 0 && lock == 0 && !m.reg("ldof2").enabled());
}

int main()
{
  testReferenceCount();
  testVoltageRules();
  testFaults();
  testLock();
  testTimedOutPutDuringGet();
  testThreads();
  if (failures) {
    std::printf("wcn_rails_host: %d failure(s)\n", failures);
    return 1;
  }
  std::printf("wcn_rails_host: all tests passed\n");
  return 0;
}
