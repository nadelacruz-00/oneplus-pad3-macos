// SPDX-License-Identifier: BSD-2-Clause-Patent
// ErhaiButtons: the three physical keys (power, vol-, vol+), read from the PMICs over SPMI (Buttons.h, SpmiObserver.h) and published
// as a HID Consumer Control (HidReports.h); IOHIDEventDriver turns them into Power / Volume Increment / Volume Decrement.
// The HID class (provenance: UPSTREAM) is the one IOHIDDevice subclass proven against this kernel collection's vtable. No
// interrupts: a kernel thread polls read only, every 10 ms while a key is busy and for a second after, every 40 ms otherwise.
//
// erhai-buttons=1 publishes the device and polls; 2 also logs every key edge and report.
// The power key with Sm8750Policy (PowerKey.h): while a Sm8750Policy service is there, a press still down after 1.5 s is a long press
// (the HID Power usage down then, up at the release); released before, Sm8750Policy is asked and either takes it or macOS gets the
// HID Power usage down and up at once. System sleep parks the poll thread between two samples and reads the keys afresh on wake.
#include <IOKit/IOService.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOLib.h>
#include <LogLine.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/hid/IOHIDDevice.h>
#include <libkern/c++/OSString.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSIterator.h>
#include <libkern/libkern.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <pexpert/pexpert.h>
#include <stdarg.h>
#include "SpmiObserver.h"
#include "Buttons.h"
#include "HidReports.h"
#include "PowerKey.h"
#include <Sm8750PowerContract.h>

using namespace erhaibuttons;

extern "C" {
// Post-mortem breadcrumb (also in the console log): the last start stage reached, negative when it failed there.
volatile int32_t erhai_buttons_stage = 0;
}

namespace {

struct Args {
  uint32_t level;   // erhai-buttons
};
Args gArgs;

uint32_t bootArg(const char *name, uint32_t fallback)
{
  uint32_t v = fallback;
  if (!PE_parse_boot_argn(name, &v, sizeof v)) v = fallback;
  return v;
}

void readArgs()
{
  gArgs.level = bootArg("erhai-buttons", 0);
}

// Explicit ldr/str, as Sm8750Dwc3 does: every store from a general register.
inline uint32_t rd32(uintptr_t a)
{
  uint32_t v;
  __asm__ volatile("ldr %w0, [%1]" : "=r"(v) : "r"(a) : "memory");
  return v;
}
inline void wr32(uintptr_t a, uint32_t v) { __asm__ volatile("str %w0, [%1]" ::"r"(v), "r"(a) : "memory"); }

struct Region {
  IOMemoryMap *map;
  uintptr_t va;
};

bool mapRegion(Region &r, uint64_t pa, uint64_t bytes)
{
  if (r.va) return true;
  const uint64_t base = pa & ~0xfffull, length = ((pa + bytes + 0xfff) & ~0xfffull) - base;
  IODeviceMemory *m = IODeviceMemory::withRange(base, length);
  r.map = m ? m->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
  if (m) m->release();
  r.va = r.map ? uintptr_t(r.map->getVirtualAddress()) + uintptr_t(pa - base) : 0;
  return r.va != 0;
}

void note(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void note(const char *fmt, ...)
{
  va_list ap;
  va_start(ap, fmt);
  erhai_log::vlogf("ErhaiButtons: ", fmt, ap);
  va_end(ap);
}

void stage(int32_t value, const char *what)
{
  erhai_buttons_stage = value;
  note("%s %d: %s", value < 0 ? "FAILED at stage" : "stage", value < 0 ? -value : value, what);
}

uint64_t nowMs()
{
  uint64_t ns = 0;
  absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
  return ns / 1000000;
}

// The SPMI arbiter's three windows, and SpmiObserver.h's Io over them.
Region gCore, gCnfg, gObsv;

uintptr_t windowBase(Window w) { return w == Window::core ? gCore.va : w == Window::cnfg ? gCnfg.va : gObsv.va; }
uint32_t ioRd(void *, Window w, uint32_t offset) { return rd32(windowBase(w) + offset); }
void ioWr(void *, Window w, uint32_t offset, uint32_t value) { wr32(windowBase(w) + offset, value); }
void ioDelay(void *, unsigned us) { IODelay(us); }
const Io gIo = {nullptr, ioRd, ioWr, ioDelay};

const char *resultName(ReadResult r) { return r == ReadResult::ok ? "ok" : r == ReadResult::error ? "error" : "timeout"; }

}  // namespace

// ------------------------------------------------------------------------------------------------------ the HID device
// An IOHIDDevice subclass (UPSTREAM) with what a device says about itself taken from HidReports.h's DeviceInfo.
class ErhaiButtonsHID : public IOHIDDevice {
  OSDeclareDefaultStructors(ErhaiButtonsHID)

public:
  Kind fKind = Kind::buttons;

  IOReturn newReportDescriptor(IOMemoryDescriptor **descriptor) const override;
  OSString *newTransportString() const override { return OSString::withCString("SPMI"); }
  OSString *newManufacturerString() const override { return OSString::withCString("UniXNU"); }
  OSString *newProductString() const override { return OSString::withCString(deviceInfo(fKind).product); }
  OSNumber *newVendorIDNumber() const override { return OSNumber::withNumber(kVendorId, 32); }
  OSNumber *newProductIDNumber() const override { return OSNumber::withNumber(deviceInfo(fKind).productId, 32); }
  OSNumber *newLocationIDNumber() const override { return OSNumber::withNumber(0x50490000u | unsigned(fKind), 32); }
  OSNumber *newPrimaryUsagePageNumber() const override { return OSNumber::withNumber(deviceInfo(fKind).usagePage, 32); }
  OSNumber *newPrimaryUsageNumber() const override { return OSNumber::withNumber(deviceInfo(fKind).usage, 32); }
};

OSDefineMetaClassAndStructors(ErhaiButtonsHID, IOHIDDevice)

IOReturn ErhaiButtonsHID::newReportDescriptor(IOMemoryDescriptor **descriptor) const
{
  const DeviceInfo &info = deviceInfo(fKind);
  *descriptor = IOBufferMemoryDescriptor::withBytes(info.descriptor, info.descriptorBytes, kIODirectionNone);
  return *descriptor ? kIOReturnSuccess : kIOReturnNoMemory;
}

// ------------------------------------------------------------------------------------------------------------ the service
class ErhaiButtons : public IOService {
  OSDeclareDefaultStructors(ErhaiButtons)

  ErhaiButtonsHID *fButtons = nullptr;
  IONotifier *fPublished = nullptr;
  int fPonApid = -1, fGpioApid = -1;
  Debounce fFilter;
  uint8_t fDown = 0, fSent = 0, fPon = 0, fGpio = 0;
  uint64_t fSamples = 0, fStartMs = 0;
  uint32_t fReadErrors = 0, fEdges = 0, fReports = 0, fSendErrors = 0;
  // the power key with Sm8750Policy (PowerKey.h)
  PowerKey fPower;
  IOService *fPolicy = nullptr;   // Sm8750Policy, looked up at each power key press until found, then kept
  uint32_t fPolicyTaken = 0, fPolicyPassed = 0;
  // system sleep: the poll thread parks between kOff and kOn
  IOLock *fLock = nullptr;
  bool fRunning = false, fSleepWanted = false, fParked = false, fWentOff = false;
  uint32_t fSleeps = 0;

  bool probeKeys();
  bool publishButtons();
  void poll();
  void send(uint8_t keys);
  IOService *policy();
  void askPolicy(uint32_t heldMs, uint8_t report);
  bool park();
  void describe(uint64_t seconds);
  static void pollThread(void *self, wait_result_t);
  static bool eventServicePublished(void *target, void *refCon, IOService *service, IONotifier *notifier);

public:
  IOService *probe(IOService *provider, SInt32 *score) override;
  bool start(IOService *provider) override;
  IOReturn setPowerState(unsigned long state, IOService *device) override;
};

OSDefineMetaClassAndStructors(ErhaiButtons, IOService)

IOService *ErhaiButtons::probe(IOService *provider, SInt32 *score)
{
  readArgs();
  if (!gArgs.level || !OSDynamicCast(IOPlatformExpertDevice, provider)) return nullptr;
  return IOService::probe(provider, score);
}

bool ErhaiButtons::start(IOService *provider)
{
  if (!IOService::start(provider)) return false;
  note("start: erhai-buttons=%u: power, vol-, vol+ over SPMI, polled every %u ms (%u ms while idle), debounce %u ms, read only",
       gArgs.level, kPollMs, kIdlePollMs, kDebounceMs);
  setProperty("erhai-buttons", gArgs.level, 32);
  if (!probeKeys() || !publishButtons()) {
    setProperty("erhai-buttons-stage", uint64_t(uint32_t(erhai_buttons_stage)), 32);
    return true;   // stays attached and does nothing more
  }
  stage(5, "poll thread");
  fStartMs = nowMs();
  fLock = IOLockAlloc();
  thread_t thread = nullptr;
  if (!fLock || kernel_thread_start(pollThread, this, &thread) != KERN_SUCCESS) {
    stage(-5, "poll thread: kernel_thread_start");
    return true;
  }
  thread_deallocate(thread);
  fRunning = true;
  registerService();
  stage(6, "running: the keys go to macOS as consumer usages Power 0x30, Volume Increment 0xE9, Volume Decrement 0xEA");
  setProperty("erhai-buttons-stage", uint64_t(uint32_t(erhai_buttons_stage)), 32);
  note("power key: held back for Sm8750Policy while its service is there (a press under 1.5 s goes to it on the release, a longer "
       "one to macOS), else reported as it happens; system sleep: the poll thread parks while suspended (power tree joined: %#x)",
       sm8750power::join(this));
  return true;
}

// Stages 1-3: the arbiter, the two key peripherals' APIDs, and their registers once (proof that the reads work).
bool ErhaiButtons::probeKeys()
{
  stage(1, "map the SPMI arbiter (core 0x0c400000, cnfg 0x0c42d000, obsv 0x0c440000)");
  if (!mapRegion(gCore, kSpmiCore, kSpmiCoreBytes) || !mapRegion(gCnfg, kSpmiCnfg, kSpmiCnfgBytes) ||
      !mapRegion(gObsv, kSpmiObsv, kSpmiObsvBytes)) {
    stage(-1, "cannot map the SPMI arbiter");
    return false;
  }
  stage(2, "SPMI arbiter v7 and the APIDs of PON (PPID 0x013) and PM8550 GPIO6 (PPID 0x18d)");
  const Arbiter arbiter = spmiArbiter(gIo);
  note("SPMI arbiter version %08x, %u peripherals%s", arbiter.version, arbiter.count, arbiter.v7 ? "" : ": not the v7 layout");
  if (!arbiter.v7) {
    stage(-2, "not an SPMI arbiter v7: nothing read");
    return false;
  }
  const Apid pon = spmiFindApid(gIo, arbiter, kPonPpid), gpio = spmiFindApid(gIo, arbiter, kGpioPpid);
  note("PON (SID 0 0x1300) APID %d owner EE %u; GPIO6 (SID 1 0x8d00) APID %d owner EE %u", pon.apid, pon.owner, gpio.apid, gpio.owner);
  if (pon.apid < 0 || gpio.apid < 0) {
    stage(-2, "a key peripheral is not in the APID map");
    return false;
  }
  fPonApid = pon.apid;
  fGpioApid = gpio.apid;

  stage(3, "raw key registers, read once");
  struct Raw {
    const char *what;
    int apid;
    uint8_t reg, value;
    ReadResult result;
    uint32_t status;
  } raw[] = {
    {"PON type", fPonApid, kRegType, 0, ReadResult::timeout, 0},
    {"PON subtype", fPonApid, kRegSubtype, 0, ReadResult::timeout, 0},
    {"PON rt", fPonApid, kRegRtStatus, 0, ReadResult::timeout, 0},
    {"GPIO6 type", fGpioApid, kRegType, 0, ReadResult::timeout, 0},
    {"GPIO6 subtype", fGpioApid, kRegSubtype, 0, ReadResult::timeout, 0},
    {"GPIO6 rt", fGpioApid, kRegRtStatus, 0, ReadResult::timeout, 0},
    {"GPIO6 mode", fGpioApid, kRegGpioMode, 0, ReadResult::timeout, 0},
    {"GPIO6 enable", fGpioApid, kRegGpioEnable, 0, ReadResult::timeout, 0},
  };
  char line[300];
  size_t used = 0;
  line[0] = 0;
  for (Raw &r : raw) {
    r.result = spmiRead8(gIo, r.apid, r.reg, &r.value, &r.status);
    if (used < sizeof line) {
      if (r.result == ReadResult::ok)
        used += size_t(snprintf(line + used, sizeof line - used, "%s%s [%02x] %02x", used ? ", " : "", r.what, r.reg, r.value));
      else
        used += size_t(snprintf(line + used, sizeof line - used, "%s%s [%02x] %s (status %08x)", used ? ", " : "", r.what, r.reg,
                                resultName(r.result), r.status));
    }
  }
  note("raw: %s", line);
  // The two peripherals' interrupt configuration as the firmware left it (read only): the facts a PMIC-arbiter interrupt path
  // would start from (docs/power-irq.md). LATCHED/PENDING set without an enable would show the latch works on its own.
  const struct {
    const char *name;
    int apid;
  } peripherals[] = {{"PON", fPonApid}, {"GPIO6", fGpioApid}};
  for (const auto &peripheral : peripherals) {
    static const uint8_t kIrqRegs[] = {kRegIntSetType, kRegIntPolarityHigh, kRegIntPolarityLow, kRegIntEnable, kRegIntLatched,
                                       kRegIntPending};
    static const char *const kIrqNames[] = {"type", "pol-high", "pol-low", "enabled", "latched", "pending"};
    used = 0;
    line[0] = 0;
    for (unsigned i = 0; i < sizeof kIrqRegs; ++i) {
      uint8_t value = 0;
      uint32_t status = 0;
      const ReadResult result = spmiRead8(gIo, peripheral.apid, kIrqRegs[i], &value, &status);
      if (used < sizeof line)
        used += size_t(result == ReadResult::ok
                         ? snprintf(line + used, sizeof line - used, "%s%s [%02x] %02x", used ? ", " : "", kIrqNames[i], kIrqRegs[i], value)
                         : snprintf(line + used, sizeof line - used, "%s%s [%02x] %s", used ? ", " : "", kIrqNames[i], kIrqRegs[i],
                                    resultName(result)));
    }
    note("irq registers %s: %s", peripheral.name, line);
  }
  if (raw[2].result != ReadResult::ok || raw[5].result != ReadResult::ok) {
    stage(-3, "the key status registers (PON 0x1310, GPIO6 0x8d10) cannot be read");
    return false;
  }
  fPon = raw[2].value;
  fGpio = raw[5].value;
  const uint8_t keys = decodeKeys(fPon, fGpio);
  note("keys now: power %s, vol- %s, vol+ %s (PON [10] %02x bits 7/6, GPIO6 [10] %02x bit 0 active low)%s",
       keys & kKeyPower ? "DOWN" : "up", keys & kKeyVolumeDown ? "DOWN" : "up", keys & kKeyVolumeUp ? "DOWN" : "up", fPon, fGpio,
       keys ? "; a key down now is reported only after it has been up once" : "");
  note("power key source: PMK8550 pon_pwrkey IRQ_TYPE_EDGE_BOTH, PON INT_RT_STS bit 7 (KPDPWR, active high); polling the same level");
  return true;
}

// Stage 4: the buttons' IOHIDDevice under this service: OSTypeAlloc, init, attach, start (UPSTREAM).
bool ErhaiButtons::publishButtons()
{
  stage(4, "HID device: Consumer Control (Power, Volume Increment, Volume Decrement)");
  ErhaiButtonsHID *hid = OSTypeAlloc(ErhaiButtonsHID);
  if (hid) hid->fKind = Kind::buttons;
  if (!hid || !hid->init(nullptr)) {
    OSSafeReleaseNULL(hid);
    stage(-4, "HID device: init");
    return false;
  }
  hid->setProperty(kIOHIDBuiltInKey, true);
  if (!hid->attach(this)) {
    OSSafeReleaseNULL(hid);
    stage(-4, "HID device: attach");
    return false;
  }
  if (!hid->start(this)) {
    hid->detach(this);
    OSSafeReleaseNULL(hid);
    stage(-4, "HID device: IOHIDDevice::start");
    return false;
  }
  fButtons = hid;
  note("HID device %s: vendor %#x product %#x, usage %#x/%#x, %u-byte descriptor, registry ID %#llx", deviceInfo(Kind::buttons).product,
       kVendorId, kProductButtons, deviceInfo(Kind::buttons).usagePage, deviceInfo(Kind::buttons).usage,
       deviceInfo(Kind::buttons).descriptorBytes, hid->getRegistryEntryID());
  // IOHIDEventDriver on the device's IOHIDInterface is what turns the reports into key events: say when it is there.
  if (OSDictionary *matching = IOService::serviceMatching("IOHIDEventService")) {
    fPublished = IOService::addMatchingNotification(gIOFirstPublishNotification, matching, eventServicePublished, this, nullptr);
    matching->release();
  }
  return true;
}

bool ErhaiButtons::eventServicePublished(void *, void *, IOService *service, IONotifier *)
{
  for (IOService *provider = service->getProvider(); provider; provider = provider->getProvider())
    if (OSDynamicCast(ErhaiButtonsHID, provider)) {
      IOService *interface = service->getProvider();
      note("event service %s published on %s of %s: macOS has the keys", service->getMetaClass()->getClassName(),
           interface ? interface->getMetaClass()->getClassName() : "-", deviceInfo(static_cast<ErhaiButtonsHID *>(provider)->fKind).product);
      break;
    }
  return true;
}

void ErhaiButtons::pollThread(void *self, wait_result_t)
{
  ErhaiButtons *input = static_cast<ErhaiButtons *>(self);
  note("poll thread running (APIDs %d and %d)", input->fPonApid, input->fGpioApid);
  uint64_t nextDescribe = 15000;
  PollPlan plan(kIdlePollMs);
  sm8750irq::WakeStats wakes = sm8750irq::wakeStats(60000);
  uint32_t fastWakes = 0;
  for (;;) {
    if (input->park()) {   // woken from a system sleep: the keys read afresh, as at start
      input->fFilter = Debounce();
      input->fPower.reset();
      plan = PollPlan(kIdlePollMs);
      note("wake %u: polling again; the keys are read afresh (a key down now is reported only after it has been up once)",
           input->fSleeps);
    }
    input->poll();
    const uint64_t now = nowMs(), elapsed = now - input->fStartMs;
    if (elapsed >= nextDescribe) {
      input->describe(elapsed / 1000);
      nextDescribe = nextDescribe < 60000 ? 60000 : nextDescribe + 300000;
    }
    const uint32_t period = plan.next(input->fFilter, now);
    sm8750irq::WakeStats::Window w;
    if (wakes.due(now, &w)) {
      note("idle: %u wakeups in %u s, irq 0 (polled: %u at %u ms while a key was busy, %u at %u ms idle)", w.wakeups, w.seconds, fastWakes,
           kPollMs, w.wakeups - fastWakes, kIdlePollMs);
      fastWakes = 0;
    }
    if (period == kPollMs) ++fastWakes;
    IOSleep(period);
    wakes.count(sm8750irq::Woke::timeout);
  }
}

void ErhaiButtons::poll()
{
  uint8_t pon = 0, gpio = 0;
  uint32_t status = 0;
  ReadResult result = spmiRead8(gIo, fPonApid, kRegRtStatus, &pon, &status);
  const char *which = "PON 0x1310";
  if (result == ReadResult::ok) {
    result = spmiRead8(gIo, fGpioApid, kRegRtStatus, &gpio, &status);
    which = "GPIO6 0x8d10";
  }
  const bool valid = result == ReadResult::ok;
  ++fSamples;
  if (valid) {
    fPon = pon;
    fGpio = gpio;
  } else if (++fReadErrors <= 5 || fReadErrors % 1000 == 0) {
    note("read error %u: %s %s (status %08x); counted as all keys up", fReadErrors, which, resultName(result), status);
  }
  const uint8_t down = fFilter.update(valid, valid ? decodeKeys(pon, gpio) : 0, nowMs());
  if (const uint8_t changed = down ^ fDown) {
    fDown = down;
    for (uint8_t bit = 1; bit & kKeysAll; bit = uint8_t(bit << 1)) {
      if (!(changed & bit)) continue;
      ++fEdges;
      if (gArgs.level >= 2)
        note("key %s %s (PON [10] %02x, GPIO6 [10] %02x)", keyName(bit), down & bit ? "down" : "up", fPon, fGpio);
    }
  }
  // The power key (PowerKey.h): with Sm8750Policy there at the press it is held back; a short press is Sm8750Policy's to take.
  const bool power = down & kKeyPower;
  const bool hold = fPower.starts(power) && policy();
  uint32_t heldMs = 0;
  const uint64_t at = nowMs();
  const uint32_t longs = fPower.longPresses();
  const PowerStep step = fPower.update(power, hold, at, &heldMs);
  const uint8_t report = fPower.report(down, kKeysAll);
  if (step == PowerStep::ask) askPolicy(heldMs, report);
  else if (fPower.longPresses() != longs)
    note("power key: held %u ms: a long press, macOS's (HID Power usage down now, up at the release)", kLongPressMs);
  if (report != fSent) send(report);   // also retries a report that failed
}

// Sm8750Policy's service by class (no link dependency): looked up at a power key press until found, then kept (a kext of the
// collection never unloads). Absent (sm8750-policy=0: it does not probe), the power key is reported as it happens.
IOService *ErhaiButtons::policy()
{
  if (fPolicy) return fPolicy;
  OSDictionary *match = IOService::serviceMatching("Sm8750Policy");
  fPolicy = match ? IOService::copyMatchingService(match) : nullptr;
  OSSafeReleaseNULL(match);
  if (fPolicy) note("power key: Sm8750Policy found: a press under %u ms is asked of it on the release (docs/policy.md 5.1)", kLongPressMs);
  return fPolicy;
}

// A held-back short press ended: Sm8750Policy takes it (sleep now, or a display wake), else macOS gets the Power usage down and up now.
void ErhaiButtons::askPolicy(uint32_t heldMs, uint8_t report)
{
  const IOReturn r = fPolicy ? fPolicy->callPlatformFunction("sm8750-policy-power-key", false, reinterpret_cast<void *>(uintptr_t(heldMs)),
                                                             nullptr, nullptr, nullptr)
                             : kIOReturnUnsupported;
  if (r == kIOReturnSuccess) {
    ++fPolicyTaken;
    note("power key: short press %u ms: Sm8750Policy took it", heldMs);
    return;
  }
  ++fPolicyPassed;
  note("power key: short press %u ms: macOS's (HID Power usage)", heldMs);
  send(uint8_t(report | kKeyPower));
  send(report);
}

// setPowerState(kOff) asks the poll thread to stop; it parks here, between two samples, until kOn. True after a park (a wake).
bool ErhaiButtons::park()
{
  if (!__atomic_load_n(&fSleepWanted, __ATOMIC_ACQUIRE)) return false;
  IOLockLock(fLock);
  const bool parking = fSleepWanted;
  if (parking) {
    fParked = true;
    IOLockWakeup(fLock, &fParked, false);
    while (fSleepWanted) IOLockSleep(fLock, &fSleepWanted, THREAD_UNINT);
    fParked = false;
  }
  IOLockUnlock(fLock);
  return parking;
}

// off = the poll thread parked (the PMIC keys are the kernel's while suspended); on = the thread polls again. Synchronous both
// ways: the park is at most one poll period away.
IOReturn ErhaiButtons::setPowerState(unsigned long state, IOService *)
{
  if (!fRunning) return sm8750power::kAckNow;
  if (state == sm8750power::kOff) {
    IOLockLock(fLock);
    __atomic_store_n(&fSleepWanted, true, __ATOMIC_RELEASE);
    uint64_t deadline = 0;
    clock_interval_to_deadline(500, kMillisecondScale, &deadline);
    while (!fParked && IOLockSleepDeadline(fLock, &fParked, deadline, THREAD_UNINT) != THREAD_TIMED_OUT) {
    }
    const bool parked = fParked;
    IOLockUnlock(fLock);
    fWentOff = true;
    note("sleep %u: %s; power key presses %u short (Sm8750Policy took %u, macOS %u), %u long", ++fSleeps,
         parked ? "the poll thread is parked (the kernel reads the power key while suspended)"
                : "the poll thread did not park within 500 ms (it parks at its next sample)",
         fPower.shortPresses(), fPolicyTaken, fPolicyPassed, fPower.longPresses());
    return sm8750power::kAckNow;
  }
  if (!fWentOff) return sm8750power::kAckNow;   // the power tree's first kOn (sm8750power::join)
  fWentOff = false;
  IOLockLock(fLock);
  __atomic_store_n(&fSleepWanted, false, __ATOMIC_RELEASE);
  IOLockWakeup(fLock, &fSleepWanted, false);
  IOLockUnlock(fLock);
  return sm8750power::kAckNow;
}

void ErhaiButtons::send(uint8_t keys)
{
  IOBufferMemoryDescriptor *report = IOBufferMemoryDescriptor::withBytes(&keys, kButtonsReportBytes, kIODirectionNone);
  const IOReturn rc = report ? fButtons->handleReport(report) : kIOReturnNoMemory;
  OSSafeReleaseNULL(report);
  ++fReports;
  if (rc == kIOReturnSuccess) fSent = keys;   // else the next sample tries again
  if (rc != kIOReturnSuccess && ++fSendErrors > 5 && fSendErrors % 1000) return;   // a failing report: the first 5, then every 1000th
  if (gArgs.level >= 2 || rc != kIOReturnSuccess)
    note("report %u: %02x (power %u, vol+ %u, vol- %u) handleReport %#x", fReports, keys, keys & kKeyPower ? 1 : 0,
         keys & kKeyVolumeUp ? 1 : 0, keys & kKeyVolumeDown ? 1 : 0, rc);
}

// Bring-up: is the thread alive, and who is attached to the buttons' IOHIDInterface (IOHIDEventDriver, and its user clients).
void ErhaiButtons::describe(uint64_t seconds)
{
  note("alive at %llu s: %llu samples, %u read errors, %u key edges, %u reports, keys %02x, PON [10] %02x, GPIO6 [10] %02x", seconds,
       fSamples, fReadErrors, fEdges, fReports, fDown, fPon, fGpio);
  char lockLine[300];   // the SPMI lock every kext shares (Sm8750Spmi.h): ours, then every kext's (two lines: ours are 320 bytes)
  sm8750spmi::format(lockLine, sizeof lockLine, Sm8750SpmiLineOurs);
  note("%s", lockLine);
  sm8750spmi::format(lockLine, sizeof lockLine, Sm8750SpmiLineAll);
  note("%s", lockLine);
  OSIterator *interfaces = fButtons->getChildIterator(gIOServicePlane);
  while (OSObject *object = interfaces ? interfaces->getNextObject() : nullptr) {
    IOService *interface = OSDynamicCast(IOService, object);
    if (!interface) continue;
    OSIterator *drivers = interface->getChildIterator(gIOServicePlane);
    unsigned n = 0;
    while (OSObject *child = drivers ? drivers->getNextObject() : nullptr) {
      IOService *driver = OSDynamicCast(IOService, child);
      unsigned users = 0;
      OSIterator *clients = driver ? driver->getClientIterator() : nullptr;
      while (OSObject *client = clients ? clients->getNextObject() : nullptr) users += OSDynamicCast(IOUserClient, client) != nullptr;
      OSSafeReleaseNULL(clients);
      note("buttons: %s -> %s, %u user client(s)", interface->getMetaClass()->getClassName(), child->getMetaClass()->getClassName(), users);
      ++n;
    }
    if (!n) note("buttons: %s has no client (no event driver: the keys go nowhere)", interface->getMetaClass()->getClassName());
    OSSafeReleaseNULL(drivers);
  }
  OSSafeReleaseNULL(interfaces);
}
