// SPDX-License-Identifier: BSD-2-Clause-Patent
// Interrupt source 0 of the nub through the sequence Apple's xHCI driver produces: a registration, an unregistration when its event
// source leaves the work loop, a registration again when it comes back, then the enables; and across two loans, each with a nub
// of its own.
#include "NubInterrupt.h"
#include <cassert>
using namespace sm8750usbhost;

struct Target {};
struct Nub {};
static int calls[3];
static void first(Target *, void *, Nub *, int) { calls[1]++; }
static void second(Target *, void *, Nub *, int) { calls[2]++; }
using Source = NubSource<void (*)(Target *, void *, Nub *, int), Target, Nub>;
static unsigned slept;
static void nap(unsigned) { slept++; }

int main() {
    Target t;
    Nub n, later;
    Source s;
    assert(!s.enable(&n) && !s.deliver());                // closed and empty
    s.open();
    assert(s.install(&t, first, nullptr, &n));
    assert(!s.install(&t, second, nullptr, &n));          // one handler
    assert(!s.deliver() && calls[1] == 0);                // registered disabled
    assert(s.enable(&n) && s.deliver() && calls[1] == 1);
    s.disable(&n);
    assert(!s.deliver());
    assert(s.remove(&n, nap, 1000) && !s.registered());   // the event source leaves its work loop
    assert(!s.enable(&n) && !s.deliver());                // nothing to enable
    assert(s.install(&t, second, nullptr, &n));           // and comes back in the same session
    assert(s.enable(&n) && s.deliver() && calls[2] == 1 && calls[1] == 1);
    assert(s.registers == 2 && s.unregisters == 1 && s.refused == 2);

    s.inFlight = 1;                                       // a delivery still running: reported, the handler goes anyway
    slept = 0;
    assert(!s.remove(&n, nap, 5) && !s.registered() && slept == 5);
    s.inFlight = 0;
    assert(s.install(&t, first, nullptr, &n) && s.enable(&n) && s.deliver() && calls[1] == 2);

    assert(s.close(nap, 1000));                           // the session ends; Apple's driver unregisters later
    assert(!s.deliver() && !s.enable(&n) && s.registered());

    s.open();                                             // the next loan, a new nub; the old registration is dropped
    assert(!s.registered() && s.install(&t, second, nullptr, &later) && s.enable(&later));
    const unsigned long long stale = s.stale;
    assert(s.remove(&n, nap, 1000) && s.registered());    // the earlier nub's event source, freed late: ignored
    s.disable(&n);
    assert(s.live() && s.deliver() && calls[2] == 2 && s.stale == stale + 2);
    assert(!s.enable(&n));                                // nor may it enable
    return 0;
}
