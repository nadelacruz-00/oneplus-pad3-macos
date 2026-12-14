// SPDX-License-Identifier: BSD-2-Clause-Patent
// The host witness (dock-power.patch, PortRole.h hostGate): the data role comes from the partner type whichever way VBUS flows.
#include "PortRole.h"
#include <cassert>
#include <cstdio>
using namespace sm8750usbhost;

static PortView view(bool connected, int vbus, Role role)
{
  PortView v;
  v.known = true;
  v.connected = connected;
  v.vbus = vbus;
  v.role.role = role;
  return v;
}

int main()
{
  assert(hostGate(true, view(true, 1, Role::host)));     // OTG adapter, bus-powered hub: we source VBUS
  assert(hostGate(true, view(true, 0, Role::host)));     // a dock with its own supply charges the tablet and is a UFP
  assert(!hostGate(true, view(true, 0, Role::device)));  // a computer or charger (DFP): device mode
  assert(!hostGate(true, view(true, 1, Role::device)));
  assert(!hostGate(true, view(true, -1, Role::host)));   // power direction not known yet
  assert(!hostGate(false, view(true, 0, Role::host)));   // stale snapshot
  assert(!hostGate(true, view(false, 0, Role::host)));   // nothing attached
  PortView unknown = view(true, 0, Role::host);
  unknown.known = false;
  assert(!hostGate(true, unknown));
  puts("PASS: host witness for sourced and sink-powered UFP partners");
}
