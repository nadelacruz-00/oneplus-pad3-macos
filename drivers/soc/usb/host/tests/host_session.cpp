// SPDX-License-Identifier: BSD-2-Clause-Patent
// The host session's boundary (PortRole.h PortSession, ControllerLoan.h): ErhaiPower's contract commits the UCSI statuses and
// publishes the observation and the presence word as its worker does after each pass; the port manager's decisions for each pass
// are Sm8750UsbHost.cpp portManager's. A status in flight leaves the session; a detach UCSI confirmed ends it; the next plug enters
// host mode again.
#include <cstdio>
#include "ChargeContract.h"
#include "UsbcObservation.h"
#include "PortRole.h"
#include "ControllerLoan.h"

namespace {

using namespace sm8750usbhost;
using erhaipower::UsbcPresence;

int gFailures = 0;

void check(bool cond, const char *msg)
{
  if (!cond) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    ++gFailures;
  }
}

constexpr uint32_t kUfp = 1u << 19 | 1u << 20 | 2u << 29;   // connected, we source VBUS, the partner a UFP (an OTG drive)
constexpr uint32_t kDfp = 1u << 19 | 1u << 29;              // connected, we sink, the partner a DFP (a computer)

// ErhaiPower's side: the UCSI contract, and after each frame the word and the observation its worker publishes.
struct Power {
  Sm8750ChargeContract c;
  uint32_t word = 0;
  uint64_t now = 1000;
  Power() { sm8750_contract_init(&c); }
  void sample() { word = UsbcPresence::next(word, c.status_valid, c.connected); }
  Sm8750UsbcObservation observation() const { return sm8750_usbc_observe(&c, 1, 1, now); }
  void link(bool up)
  {
    sm8750_contract_link(&c, up);
    c.initialized = up;
    sample();
  }
  void frame(uint32_t opcode, uint32_t cci, uint32_t flags, bool inFlight)
  {
    uint8_t f[64] = {};
    sm8750_contract_put32(f, SM8750_CONTRACT_OWNER);
    sm8750_contract_put32(f + 4, 1);
    sm8750_contract_put32(f + 8, opcode);
    f[13] = 1;  // UCSI 1.0
    sm8750_contract_put32(f + 16, cci);
    sm8750_contract_put32(f + 28, flags);
    if (inFlight) c.in_flight = SM8750_CONTRACT_READ;
    sm8750_contract_receive(&c, now, f, opcode == SM8750_CONTRACT_NOTIFY ? 24 : sizeof f);
    sample();
  }
  void status(uint32_t flags)  // GET_CONNECTOR_STATUS, then the ACK that commits it
  {
    c.stage = Sm8750ContractStatus;
    frame(SM8750_CONTRACT_READ, 1u << 31 | 9u << 8, flags, true);
    frame(SM8750_CONTRACT_READ, 1u << 29, 0, true);
  }
  void notify() { frame(SM8750_CONTRACT_NOTIFY, 0, 0, false); }
  void commandComplete()  // the notification read: a command's completion, then its ACK
  {
    frame(SM8750_CONTRACT_READ, 1u << 31, 0, true);
    frame(SM8750_CONTRACT_READ, 1u << 29, 0, true);
  }
  void connectorChange() { frame(SM8750_CONTRACT_READ, 1u << 1, 0, true); }  // the notification read: connector 1 changed
};

// Sm8750UsbHost's port manager, one pass's decisions in portManager's order; the loan's hardware steps succeed.
struct Manager {
  PortWitnesses w;
  PortView v;
  PortSession session;
  RoleSwitch rs;
  ControllerLoan loan;
  LoanEnd ended = LoanEnd::none;
  bool fresh = false;
  Manager()
  {
    rs.enabled = true;
    rs.debounceMs = 1000;
  }
  SwitchAction pass(const Sm8750UsbcObservation &o, const uint32_t *presence, uint64_t now)
  {
    fresh = observePort(w, o, now);
    v = portView(w);
    const bool detached = session.follow(fresh, v, presence);
    if (detached) rs.detached(now);
    const bool connected = session.connected && !detached;
    SwitchAction a = rs.step(session.host ? Role::host : Role::device, connected, now);
    ended = LoanEnd::none;
    if (loan.phase == LoanPhase::host) {
      ended = loan.end(now, connected, session.host, true);
      if (ended != LoanEnd::none) a = SwitchAction::toDevice;
    }
    if (a == SwitchAction::toHost) {
      if (loan.begin(now, 0, false)) {
        loan.started();
        rs.done(a, true);
      }
    } else if (a == SwitchAction::toDevice && loan.returning()) {
      loan.returned(true, true, true);
      rs.done(a, true);
      if (loanEndBars(ended)) rs.failedThisConnection = true;
    }
    if (!connected) loan.disconnected();
    return a;
  }
  SwitchAction pass(const Power &p) { return pass(p.observation(), &p.word, p.now); }
  bool hosting() const { return loan.phase == LoanPhase::host && rs.current == Role::host; }
  bool clean() const { return ended == LoanEnd::none && !rs.failedThisConnection; }
};

// A UFP plugged in: host mode after the debounce.
void enter(Power &p, Manager &m, const char *what)
{
  m.pass(p);
  p.now += m.rs.debounceMs;
  check(m.pass(p) == SwitchAction::toHost && m.hosting(), what);
}

void testStatusInFlight()
{
  Power p;
  Manager m;
  p.link(true);
  m.pass(p);
  p.status(kUfp);
  enter(p, m, "a UFP: host mode");

  p.now += 100;
  p.notify();
  check(m.pass(p) == SwitchAction::none && !m.fresh, "a notification pending: the snapshot is not fresh ...");
  check(m.hosting() && m.clean(), "... and the session goes on, nothing held against the connection");
  p.now += 100;
  p.commandComplete();
  check(m.pass(p) == SwitchAction::none && m.fresh && m.hosting() && m.clean(), "the notification a command's completion: the session goes on");

  p.now += 5000;
  p.notify();
  m.pass(p);
  p.status(kUfp);
  check(m.pass(p) == SwitchAction::none && m.hosting() && m.clean(), "the 5 s refresh's notification and status: the session goes on");

  p.now += SM8750_CONTRACT_FRESH_MS + 1;
  check(m.pass(p) == SwitchAction::none && !m.fresh && m.hosting() && m.clean(), "a snapshot past its age: the session goes on");

  p.link(false);
  check(m.pass(p) == SwitchAction::none && m.hosting() && m.clean(), "UCSI lost: the session goes on");
  p.link(true);
  p.status(kUfp);
  check(m.pass(p) == SwitchAction::none && m.hosting() && m.clean() && UsbcPresence::detaches(p.word) == 0,
        "UCSI back with the UFP: no detach, the session goes on");
}

void testDetach()
{
  Power p;
  Manager m;
  p.link(true);
  p.status(kUfp);
  enter(p, m, "a UFP: host mode");

  p.notify();
  p.connectorChange();
  check(m.pass(p) == SwitchAction::none && m.hosting() && m.clean(), "a connector change, its status not read yet: the session goes on");
  p.status(0);
  check(UsbcPresence::detaches(p.word) == 1, "the port read empty: one detach");
  check(m.pass(p) == SwitchAction::toDevice && m.ended == LoanEnd::unplug, "the detach ends the session (unplug)");
  check(m.loan.phase == LoanPhase::device && !m.loan.latched && !m.rs.failedThisConnection,
        "the controller back to device mode, nothing held against the next connection");

  p.now += 3000;
  p.status(kUfp);
  enter(p, m, "the next plug: host mode again");

  p.status(0);
  p.status(kUfp);
  check(m.pass(p) == SwitchAction::toDevice && m.ended == LoanEnd::unplug,
        "unplugged and plugged in again within one status read: the detach ends the session");
  check(m.pass(p) == SwitchAction::none && m.rs.deadline() == p.now + m.rs.debounceMs, "the new connection waits its own debounce");
  p.now += m.rs.debounceMs;
  check(m.pass(p) == SwitchAction::toHost && m.hosting(), "the new connection: host mode again");

  p.link(false);
  m.pass(p);
  p.link(true);
  p.status(0);
  check(m.pass(p) == SwitchAction::toDevice && m.ended == LoanEnd::unplug,
        "unplugged while UCSI was away: the detach counted on its return ends the session");
}

void testRole()
{
  Power p;
  Manager m;
  p.link(true);
  p.status(kUfp);
  enter(p, m, "a UFP: host mode");
  p.status(kDfp);
  check(m.pass(p) == SwitchAction::toDevice && m.ended == LoanEnd::role && m.rs.failedThisConnection,
        "the partner a DFP by a committed status: device mode, the connection done with host mode");
  p.status(kUfp);
  m.pass(p);
  p.now += m.rs.debounceMs;
  check(m.pass(p) == SwitchAction::none && m.rs.current == Role::device, "the same connection a UFP again: device mode stays");
  p.status(0);
  m.pass(p);
  p.status(kUfp);
  enter(p, m, "after the detach, the next plug: host mode");

  check(loanEndBars(LoanEnd::timeout) && loanEndBars(LoanEnd::role) && !loanEndBars(LoanEnd::unplug),
        "an expired budget or a role bars the connection, an unplug does not");
}

void testNoUcsi()
{
  for (int published = 0; published < 2; ++published) {
    Power p;
    Manager m;
    for (int i = 0; i < 3; ++i, p.now += 2000)
      check(m.pass(Sm8750UsbcObservation{}, published ? &p.word : nullptr, p.now) == SwitchAction::none && m.loan.phase == LoanPhase::idle &&
                m.rs.current == Role::device && !m.rs.deadline(),
            published ? "UCSI never up, the word unknown: device mode, no loan" : "no presence word: device mode, no loan");
  }
}

}  // namespace

int main()
{
  testStatusInFlight();
  testDetach();
  testRole();
  testNoUcsi();
  if (gFailures) return 1;
  std::printf("usb-host-session: ok\n");
  return 0;
}
