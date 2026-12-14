// SPDX-License-Identifier: BSD-2-Clause-Patent
// Sm8750WifiEthernet: the macOS side of the Wi-Fi path as docs/drivers/wifi.md section 5.2 B settles it — **an Ethernet-like
// interface, not a Wi-Fi one**: an IOEthernetController whose interface is the tablet's built-in primary en0, as a MacBook's
// Wi-Fi is. With Sm8750Wifi's level 8 it carries the station's frames (802.3 both ways) through Sm8750Wifi's network boundary
// (Sm8750WifiNet.h): it attaches with sm8750_wifi_net_attach, its output goes to sm8750_wifi_net_send, Sm8750Wifi's thread hands it
// the received frames and the link's state (up once the port is authorized, down when the association ends). EAPOL frames
// never come here: they are the 802.1X port's (docs §13.7).
//
// Why a separate kext: the controller needs IONetworkingFamily, and Sm8750Wifi — which owns the chip, the rails and the DMA
// window — needs nothing of it. Its provider is Sm8750Wifi, the Wi-Fi function, which carries what a Mac's device tree carries
// on its Wi-Fi function (built-in, network-interface-unit-en = 0, local-mac-address) and registers at its start, before any
// firmware is there and whatever the radio does later. So the interface exists from the boot on, link down until the station's
// port opens:
//   - IONetworkInterface takes IOBuiltin from its controller's provider's built-in property, and IOPrimaryInterface is that
//     property with unit 0 (IONetworkingFamily IONetworkInterface.cpp, init and setUnitNumber);
//   - configd's InterfaceNamer gives the unit the provider reserves (network-interface-unit-en) at once, without waiting for
//     the registry to go quiet (configd Plugins/InterfaceNamer/NetworkInterfaceUtil.c, NetworkInterfaceGetReservedRange);
//   - IOTimeSyncClockManager takes its clock identifier from the first built-in Ethernet-class interface's MAC: at its start
//     if the interface is registered by then, else once the interface is published with its BSD name (IOTimeSyncFamily
//     IOTimeSyncClockManager::start, interfaceMatched, delayedClockIDLookup). clocksyncd, and WindowServer behind it, wait for
//     that clock, so login depends on this interface existing, never on the radio.
// It links against Sm8750Wifi (a library dependency) for the boundary functions.
//
// The address: the provider's local-mac-address, the tablet's own /chosen/mac-address-wifi0 (the loader writes the same bytes
// to NVRAM ROM), else the build's placeholder; the station's virtual device takes the same one.
#include <IOKit/IOLib.h>
#include <LogLine.h>
#include <IOKit/IOService.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/IOBSD.h>   // kIOBSDNameKey
#include <pexpert/pexpert.h>
#include <sys/errno.h>
#include <sys/kpi_mbuf.h>
#include <net/kpi_interface.h>
#include <net/if.h>   // IFF_UP, IFF_RUNNING
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-anon-enum-enum-conversion"   // the family's headers mix anonymous enums
#define __PRIVATE_SPI__   // the shipped family uses IONetworkController's reserved slots 2-5
#include <IOKit/network/IOEthernetController.h>
#include <IOKit/network/IOEthernetInterface.h>
#include <IOKit/network/IONetworkMedium.h>
#include <IOKit/network/IOBasicOutputQueue.h>
#pragma clang diagnostic pop
#include "Sm8750WifiNet.h"
#include "WifiApple80211.h"   // kSheng*: the UniXNU-sheng binding bits, read where the medium is chosen (below; the class
                              // that acts on them is included at the end of this file)

namespace {
constexpr UInt64 kLinkSpeed = 150 * 1000000ULL;      // what a 2.4 GHz link of this chip reaches; macOS shows it, nothing more

void note(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void note(const char *fmt, ...)
{
  va_list ap;
  va_start(ap, fmt);
  erhai_log::vlogf("Sm8750WifiEthernet: ", fmt, ap);
  va_end(ap);
}
}  // namespace

class Sm8750WifiEthernet : public IOEthernetController {
  OSDeclareDefaultStructors(Sm8750WifiEthernet)

  IOEthernetInterface *fInterface = nullptr;
  // Direct output callers take errno; the family queue takes an IOOutputStatus.
  bool fTxErrno = true;
  // A work loop of its own (Sm8750UsbNet's pattern). Boot 10g: without one the controller had its provider's (IOResources,
  // none), the family's command gate never ran, and en0 was UP and RUNNING in ifconfig while enable() was never called and
  // not one frame reached outputPacket.
  IOWorkLoop *fWorkLoop = nullptr;
  IOEthernetAddress fAddress = {};   // the provider's local-mac-address (start); the station's when a join names its own
  bool fAttached = false;
  IOBasicOutputQueue *fQueue = nullptr;   // owned by IONetworkController
  bool fQueueEnabled = false, fQueueLink = false, fQueueRunning = false;  // fWorkLoop only
  enum class QueueOp : uintptr_t { enable, link, service };
  static IOReturn queueWorkLoopAction(OSObject *owner, void *arg0, void *arg1, void *, void *);
  void runQueueOp(QueueOp op, bool value = false);
  UInt32 sendPacket(mbuf_t packet, bool queued);
  UInt32 queuedOutput(mbuf_t packet, void *) { return sendPacket(packet, true); }
  static uint32_t queueAction(void *ctx, sm8750_wifi_queue_action action);
  UInt64 fTxFrames = 0, fTxDrops = 0, fRxFrames = 0, fRxDrops = 0, fLinkChanges = 0;
  // after boot 10f-c (the port open, en0 "link up", and not one frame of en0's ever handed to Sm8750Wifi): why each output was
  // dropped, whether the stack brought the interface up at all, and the first frames each way (length, type, group bit)
  UInt64 fTxDown = 0, fTxSize = 0, fTxRefused = 0, fEnables = 0, fDisables = 0;
  int fLastRefusal = 0;
  unsigned fRxLogged = 0;
  void counters(const char *why);

  static void netInput(void *ctx, const uint8_t *frame, uint32_t length);
  static void netLink(void *ctx, int up, const uint8_t *mac);

 protected:
  // Called after the link state and selected medium are updated. The plain
  // Ethernet personality has no additional event work; Sm8750Wifi80211 uses
  // the hook for the sheng event pair.
  virtual void linkChanged(bool) {}
  void syncRunning(bool authorized, bool force = false);

  // The link's medium, for Sm8750Wifi80211 (the subclass included at the end of this file): the Ethernet one is always there,
  // the IEEE 802.11 one (sm8750-wifi-sheng bit 0x1, the UniXNU-sheng macOS fact: "the framework lists wireless interfaces by
  // this media type" — their en0's SIOCGIFMEDIA answer, ShengEthernet.cpp:271-277) beside it while the apple80211 front end
  // runs, and which of the two is the selected medium is a run-time switch (machdep.sm8750_wifi_sheng re-selects).
  IONetworkMedium *fMedium = nullptr;
  IONetworkMedium *fMedium11 = nullptr;
  bool fMedium11On = false, fLinkUp = false;

 protected:   // Sm8750Wifi80211's free() reaches the chain (the medium members above too: applyMedium re-selects them)
  IOOutputQueue *createOutputQueue() override
  {
    fQueue = IOBasicOutputQueue::withTarget(this, static_cast<IOOutputAction>(&Sm8750WifiEthernet::queuedOutput), 0);
    return fQueue;
  }
  bool createWorkLoop() override
  {
    fWorkLoop = IOWorkLoop::workLoop();
    return fWorkLoop != nullptr;
  }
  void free() override
  {
    OSSafeReleaseNULL(fWorkLoop);
    IOEthernetController::free();
  }

 public:
  IOWorkLoop *getWorkLoop() const override { return fWorkLoop; }
  bool start(IOService *provider) override;
  void stop(IOService *provider) override;
  IOReturn getHardwareAddress(IOEthernetAddress *address) override
  {
    *address = fAddress;
    return kIOReturnSuccess;
  }
  IOReturn enable(IONetworkInterface *) override
  {
    runQueueOp(QueueOp::enable, true);
    ++fEnables;
    note("the interface is brought up (enable %llu): the stack may send now%s", fEnables, fLinkUp ? "" : " (the link is down)");
    return kIOReturnSuccess;
  }
  IOReturn disable(IONetworkInterface *) override
  {
    runQueueOp(QueueOp::enable, false);
    ++fDisables;
    note("the interface is taken down (disable %llu)", fDisables);
    return kIOReturnSuccess;
  }
  UInt32 getFeatures() const override { return kIONetworkFeatureNoBSDWait; }
  UInt32 outputPacket(mbuf_t packet, void *) override { return sendPacket(packet, false); }
  IOReturn setPromiscuousMode(bool) override { return kIOReturnSuccess; }
  IOReturn setMulticastMode(bool) override { return kIOReturnSuccess; }
  IOReturn setMulticastList(IOEthernetAddress *, UInt32) override { return kIOReturnSuccess; }
};

OSDefineMetaClassAndStructors(Sm8750WifiEthernet, IOEthernetController)

void Sm8750WifiEthernet::counters(const char *why)
{
  ifnet_t ifp = fInterface ? fInterface->getIfnet() : nullptr;
  const uint32_t flags = ifp ? uint32_t(ifnet_flags(ifp)) : 0;
  OSString *name = fInterface ? OSDynamicCast(OSString, fInterface->getProperty(kIOBSDNameKey)) : nullptr;
  note("%s: %s (%s), interface flags %#x (up %u, running %u), enables %llu; out %llu sent, dropped %llu (link down %llu, "
       "size %llu, refused %llu, last %d); family queue dropped %u; in %llu, dropped %llu",
       why, name ? name->getCStringNoCopy() : "no BSD name yet", ifp ? "attached to the network stack" : "not attached",
       flags, (flags & IFF_UP) ? 1u : 0u, (flags & IFF_RUNNING) ? 1u : 0u, fEnables, fTxFrames, fTxDrops, fTxDown, fTxSize,
       fTxRefused, fLastRefusal, fQueue ? fQueue->IOBasicOutputQueue::getDropCount() : 0, fRxFrames, fRxDrops);
}

// A received frame, on Sm8750Wifi's thread (one at a time): into an mbuf of the family's and up the stack.
void Sm8750WifiEthernet::netInput(void *ctx, const uint8_t *frame, uint32_t length)
{
  auto *self = static_cast<Sm8750WifiEthernet *>(ctx);
  if (!self || !self->fInterface || !frame || length < 14 || length > SM8750_WIFI_NET_FRAME_MAX) return;
  mbuf_t m = self->allocatePacket(length);
  if (!m) {
    ++self->fRxDrops;
    return;
  }
  if (mbuf_copyback(m, 0, length, frame, MBUF_DONTWAIT) != 0) {
    self->freePacket(m);
    ++self->fRxDrops;
    return;
  }
  self->fInterface->inputPacket(m, length);
  if (ifnet_t ifp = self->fInterface->getIfnet()) {
    if (ifnet_capabilities_supported(ifp) & IFCAP_SKYWALK)
      ifnet_stat_increment_in(ifp, 1, length, 0);
  }
  ++self->fRxFrames;
  if (self->fRxLogged < 6) {
    ++self->fRxLogged;
    note("in: frame %llu, %u bytes, type %#06x, %s", self->fRxFrames, length, unsigned(frame[12] << 8 | frame[13]),
         (frame[0] & 1) ? "group addressed" : "to us");
  }
}

// The link's state, on Sm8750Wifi's thread (and once from the attach).
void Sm8750WifiEthernet::netLink(void *ctx, int up, const uint8_t *mac)
{
  auto *self = static_cast<Sm8750WifiEthernet *>(ctx);
  if (!self) return;
  const bool now = up != 0;
  // The station takes en0's address unless a join profile names one of its own (WifiProfile.h, mac=); en0 then takes the
  // station's, as a Mac's Wi-Fi interface takes a private address, so that its frames carry the source the station joined with.
  if (mac && now && memcmp(mac, self->fAddress.bytes, sizeof self->fAddress.bytes) != 0) {
    ifnet_t ifp = self->fInterface ? self->fInterface->getIfnet() : nullptr;
    const errno_t rc = ifp ? ifnet_set_lladdr(ifp, mac, sizeof self->fAddress.bytes) : ENXIO;
    if (!rc) memcpy(self->fAddress.bytes, mac, sizeof self->fAddress.bytes);
    note("the station joined with an address of its own (a join profile names one): the interface %s (%d)",
         rc ? "cannot take it, its frames carry the wrong source" : "takes it", rc);
  }
  self->runQueueOp(QueueOp::link, now);
  if (now == self->fLinkUp) { self->syncRunning(now); return; }
  self->fLinkUp = now;
  ++self->fLinkChanges;
  IONetworkMedium *medium = (self->fMedium11On && self->fMedium11) ? self->fMedium11 : self->fMedium;
  self->setLinkStatus(now ? (kIONetworkLinkValid | kIONetworkLinkActive) : kIONetworkLinkValid, medium,
                      now ? kLinkSpeed : 0);
  self->syncRunning(now, true);
  self->linkChanged(now);
  note("the link is %s (Sm8750Wifi's port %s)", now ? "up" : "down", now ? "is authorized" : "closed: the association ended");
  self->counters(now ? "at the link's up" : "at the link's down");
}

// Family enable can set RUNNING while the station is still waiting for its
// first profile. A repeated down is also meaningful after late BSD attach or
// re-enable; repair only this bit, without changing administrative IFF_UP.
void Sm8750WifiEthernet::syncRunning(bool authorized, bool force)
{
  ifnet_t ifp = fInterface ? fInterface->getIfnet() : nullptr;
  if (ifp) {
    if (!force && ((ifnet_flags(ifp) & IFF_RUNNING) != 0) == authorized) return;
    ifnet_set_flags(ifp, authorized ? IFF_RUNNING : 0, IFF_RUNNING);
    const uint32_t flags = uint32_t(ifnet_flags(ifp));
    note("the authorized link set IFF_RUNNING=%u (Sm8750WifiBsdLinkV1 ifnet flags %#x; DHCP gate %s)", (flags & IFF_RUNNING) ? 1u : 0u, flags,
         (flags & IFF_RUNNING) ? "open" : "closed");
  }
}

void Sm8750WifiEthernet::runQueueOp(QueueOp op, bool value)
{
  if (!fWorkLoop || !fQueue) return;
  fWorkLoop->runAction(&Sm8750WifiEthernet::queueWorkLoopAction, this,
                       reinterpret_cast<void *>(static_cast<uintptr_t>(op)), value ? this : nullptr);
}

// All IOBasicOutputQueue control calls (setCapacity/start/stop/flush/service) run
// under fWorkLoop per IOBasicOutputQueue.h, matching Sm8750UsbNet's serialization.
IOReturn Sm8750WifiEthernet::queueWorkLoopAction(OSObject *owner, void *arg0, void *arg1, void *, void *)
{
  auto *self = static_cast<Sm8750WifiEthernet *>(owner);
  const auto op = static_cast<QueueOp>(reinterpret_cast<uintptr_t>(arg0));
  const bool value = arg1 != nullptr;
  if (!self->fQueue) return kIOReturnSuccess;
  if (op == QueueOp::service) {
    if (self->fQueueRunning) self->fQueue->IOBasicOutputQueue::service(IOBasicOutputQueue::kServiceAsync);
    return kIOReturnSuccess;
  }
  if (op == QueueOp::link) self->fQueueLink = value;
  else self->fQueueEnabled = value;
  const bool run = self->fQueueEnabled && self->fQueueLink;
  if (run != self->fQueueRunning) {
    // Direct calls to the concrete k27 family implementations (same pattern as Sm8750UsbNet).
    self->fQueue->IOBasicOutputQueue::setCapacity(run ? SM8750_WIFI_NET_QUEUE_SLOTS : 0);
    if (run) self->fQueue->IOBasicOutputQueue::start();
    else {
      self->fQueue->IOBasicOutputQueue::stop();  // waits for an in-flight output callback
      self->fQueue->IOBasicOutputQueue::flush();
    }
    self->fQueueRunning = run;
  }
  return kIOReturnSuccess;
}

UInt32 Sm8750WifiEthernet::sendPacket(mbuf_t packet, bool queued)
{
  const size_t length = mbuf_pkthdr_len(packet);
  const int rc = length <= SM8750_WIFI_NET_FRAME_MAX ? sm8750_wifi_net_send_mbuf(this, packet, uint32_t(length), queued) : EMSGSIZE;
  if (queued && rc == EAGAIN) return kIOReturnOutputStall;  // only the family owns this mbuf
  freePacket(packet);
  if (!rc) {
    if (ifnet_t ifp = fInterface ? fInterface->getIfnet() : nullptr) {
      if (ifnet_capabilities_supported(ifp) & IFCAP_SKYWALK)
        ifnet_stat_increment_out(ifp, 1, 0, 0);
    }
    ++fTxFrames;
    return kIOReturnOutputSuccess;
  }
  ++fTxDrops;
  if (rc == ENETDOWN) ++fTxDown;
  else if (rc == EMSGSIZE) ++fTxSize;
  else ++fTxRefused;
  fLastRefusal = rc;
  return !queued && fTxErrno ? UInt32(rc) : kIOReturnOutputDropped;
}

uint32_t Sm8750WifiEthernet::queueAction(void *ctx, sm8750_wifi_queue_action action)
{
  auto *self = static_cast<Sm8750WifiEthernet *>(ctx);
  switch (action) {
  case SM8750_WIFI_TX_RESUME:
    self->runQueueOp(QueueOp::service);
    return 0;
  case SM8750_WIFI_TX_DROP_COUNT:
    return self->fQueue ? self->fQueue->IOBasicOutputQueue::getDropCount() : 0;
  }
  return 0;
}

bool Sm8750WifiEthernet::start(IOService *provider)
{
  if (!IOEthernetController::start(provider)) return false;
  if (!fQueue || getOutputQueue() != fQueue) {
    note("cannot install the family output queue");
    return false;
  }
  uint32_t txErrno = 1;
  if (!PE_parse_boot_argn("sm8750-wifi-txerr", &txErrno, sizeof txErrno)) txErrno = 1;
  fTxErrno = txErrno != 0;
  // The address Sm8750Wifi gives its function (Sm8750Wifi::start always sets it), read before attachInterface publishes it.
  if (OSData *mac = OSDynamicCast(OSData, provider->getProperty("local-mac-address")))
    if (mac->getLength() == sizeof fAddress.bytes) memcpy(fAddress.bytes, mac->getBytesNoCopy(), sizeof fAddress.bytes);

  // The medium: Ethernet auto full duplex (what the interface has been until now), and — while the apple80211 front end runs
  // — an IEEE 802.11 auto one beside it, the UniXNU-sheng macOS-verified form (their en0's SIOCGIFMEDIA answer; the family
  // answers that ioctl from this dictionary, ShengEthernet.cpp:271-277). sm8750-wifi-sheng bit 0x1 selects the 802.11 one from
  // the start; both stay published either way, so the run-time switch (machdep.sm8750_wifi_sheng, Sm8750Wifi80211::applyMedium)
  // only re-selects, never re-publishes.
  uint32_t apple80211On = 0, sheng = 0;
  PE_parse_boot_argn("sm8750-wifi-apple80211", &apple80211On, sizeof apple80211On);
  PE_parse_boot_argn("sm8750-wifi-sheng", &sheng, sizeof sheng);
  OSDictionary *media = OSDictionary::withCapacity(2);
  IONetworkMedium *medium = IONetworkMedium::medium(IOMediumType(kIOMediumEthernetAuto) | IOMediumType(kIOMediumOptionFullDuplex),
                                                    kLinkSpeed);
  if (apple80211On) {
    if (IONetworkMedium *medium11 = IONetworkMedium::medium(IOMediumType(kIOMediumIEEE80211Auto), kLinkSpeed)) {
      if (IONetworkMedium::addMedium(media, medium11)) fMedium11 = medium11;
      else medium11->release();
    }
  }
  if (!media || !medium || !IONetworkMedium::addMedium(media, medium) || !publishMediumDictionary(media)) {
    OSSafeReleaseNULL(media);
    OSSafeReleaseNULL(medium);
    OSSafeReleaseNULL(fMedium11);
    note("cannot publish the medium");
    return false;
  }
  media->release();
  fMedium = medium;   // kept for the link's changes (released in stop)
  fMedium11On = apple80211On != 0 && (sheng & sm8750wifi::a80211::kShengMedium) != 0 && fMedium11 != nullptr;
  IONetworkMedium *selected = fMedium11On ? fMedium11 : medium;
  setSelectedMedium(selected);
  // The interface exists and is valid, but there is no link until Sm8750Wifi's port is authorized.
  setLinkStatus(kIONetworkLinkValid, selected, 0);
  if (fMedium11)
    note("the medium dictionary carries an IEEE 802.11 auto medium beside the Ethernet one (sm8750-wifi-apple80211): %s is "
         "selected (sm8750-wifi-sheng bit 0x1, machdep.sm8750_wifi_sheng re-selects at run time)",
         fMedium11On ? "the 802.11 one" : "the Ethernet one");
  if (!attachInterface(reinterpret_cast<IONetworkInterface **>(&fInterface), false)) {
    note("cannot attach the interface");
    return false;
  }
  // IOBuiltin came from the provider's built-in property (IONetworkInterface::init); configd names the interface with the unit
  // the provider reserves, and IOPrimaryInterface follows at that naming (IONetworkInterface::setUnitNumber).
  fInterface->registerService(kIOServiceSynchronous);
  // Sm8750Wifi's network boundary: from here its thread may hand frames and the link's state to this driver.
  sm8750_wifi_net_client client;
  bzero(&client, sizeof client);
  client.version = SM8750_WIFI_NET_VERSION;
  client.ctx = this;
  client.input = &Sm8750WifiEthernet::netInput;
  client.link = &Sm8750WifiEthernet::netLink;
  const int rc = sm8750_wifi_net_attach_queue(&client, &Sm8750WifiEthernet::queueAction);
  fAttached = rc == 0;
  // The BSD name comes later, from configd (the counters' lines carry it): getUnitNumber() is 0 until then.
  const OSObject *builtIn = fInterface->getProperty(kIOBuiltin);
  note("the interface is published (MAC %02x:%02x:%02x:..:%02x, %s, link down until the station's port is authorized, its own "
       "work loop %s; macOS names it with the unit Sm8750Wifi reserves); Sm8750Wifi's data path %s",
       fAddress.bytes[0], fAddress.bytes[1], fAddress.bytes[2], fAddress.bytes[5],
       builtIn == kOSBooleanTrue ? "built in" : "NOT built in", fWorkLoop ? "running" : "MISSING",
       fAttached ? "attached" : rc == ENODEV ? "not there (below level 6)" : "refused the attach");
  return true;
}

void Sm8750WifiEthernet::stop(IOService *provider)
{
  if (fAttached) sm8750_wifi_net_detach(this);   // returns when no callback of ours runs
  fAttached = false;
  runQueueOp(QueueOp::link, false);
  counters("at the stop");
  if (fInterface) {
    detachInterface(fInterface);
    OSSafeReleaseNULL(fInterface);
  }
  OSSafeReleaseNULL(fMedium);
  OSSafeReleaseNULL(fMedium11);
  IOEthernetController::stop(provider);
}

// sm8750-wifi-apple80211=1: the same controller as a Wi-Fi interface for airportd (docs/drivers/wifi-menu.md section 5): a
// subclass of the class above, kept in its own file and compiled in this translation unit (it needs the class's declaration).
#include "Sm8750Wifi80211.h"
