<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
# Contribution examples

[中文](contributing-examples.md)

Each pair below is taken from a pull request this project received, shortened to the lines that matter; comments that describe omitted code are ours. The first block is what was submitted; the second is what the reference does or what was merged. Rule numbers refer to the [design rules](../CONTRIBUTING.en.md#design-rules). Values and identifiers are this repository's; the pattern is what to recognise in your own change.

Most of these submissions also contained valuable work — a correct register table, a real root cause, a measurement nobody had made — and that part was merged or credited. The patterns below are what made the rest unmergeable.

## Patterns that were rewritten

### 1. Voting over storage that does not keep the data (rule 1)

```c
/* 64-byte records across measured >11% 1->0 bit decay. */
#define STAGE0_MIRROR_COUNT                   23u
#define STAGE0_REQUEST_MAGIC_CORRECTABLE_BITS 5u
#define STAGE0_REQUEST_BODY_CORRECTABLE_BITS  6u
/* Read all 23 copies uncached and take each bit by majority. */
```

```c
/* DRAM is not refreshed through a cold reset, so nothing stored there is
 * guaranteed to survive it. The PMIC's SDAM stays powered, and UEFI and
 * the kernel already write it over SPMI. */
spmi_write8(SDAM_BOOT_REQUEST, request);
```

- **What was wrong:** the record stays in memory that decays during reset; 23 copies and bit budgets fitted to one measurement on one device replace a hardware fact with a probability.
- **What the reference does:** state that must cross a reset lives in storage that is powered across it; the repository already had the path to that storage.

### 2. A retry around a call that already retries (rules 1, 2)

```cpp
struct ControlPolicy {
    // 3 retries spaced by the driver's 500 ms link-drop window.
    static constexpr unsigned maxAttempts = 3;
    static constexpr uint64_t retryIntervalMs = 500;
    unsigned attempts = 0;
    uint64_t nextRetryMs = 0;
};
```

```cpp
// awake() already retries the handshake; there is no outer loop.
// Contacts are released as oneplus-pogo-keyboard.c does: only after a
// receive error and 250 ms without a touchpad packet.
if (touching && tpRxErr && now - lastTpRx >= 250 /* ms */)
    releaseContacts();
```

- **What was wrong:** a second retry layer wraps one that exists, and 500 ms is the Linux driver's link-silence timeout, not a retry interval; reused as a release threshold, it also cut off a three-finger drag that paused for half a second.
- **What the reference does:** the retry lives inside the handshake, and contacts are released only on a receive error followed by 250 ms of silence.

### 3. A cited source with a different value and bit (rule 2)

```cpp
// Poll POLL_CFG_GDSCR per Linux drivers/clk/qcom/gdsc.c (gdsc_poll_status, 10 ms bound).
constexpr unsigned kSleepGdscPollUs = 10000;
template <class H> bool waitGdscState(H &h, uint32_t gdsc, bool wantOn)
{
    return waitSleepGcc(h, gdsc + kGdscCfgOff, kGdscPowerUpComplete,
                        wantOn ? kGdscPowerUpComplete : 0u, kSleepGdscPollUs);
}
```

```cpp
// drivers/clk/qcom/gdsc.c: "off" is GDSC_POWER_DOWN_COMPLETE (BIT(15)) set, polled
// for STATUS_POLL_TIMEOUT_US (2000); a VOTABLE GDSC is not polled on disable, only
// udelay(TIMEOUT_US) (500). One helper in drivers/common/ for every driver.
constexpr uint32_t kPowerDownComplete = 1u << 15;
constexpr unsigned kStatusPollUs = 2000, kVotableOffUs = 500;
inline bool gdscOff(const Hw &hw, uint32_t gdsc) { return gcc(hw, gdsc + kGdscCfgOff) & kPowerDownComplete; }
```

- **What was wrong:** the comment names the right file, but the bound is five times the driver's, "off" is tested as "power-up-complete clear" instead of "power-down-complete set", and three drivers each carried their own copy of the loop.
- **What the reference does:** `gdsc.c` polls BIT(15) for at most 2000 µs and only delays 500 µs for a votable GDSC; `clk-branch.c` waits up to 200 µs for a branch clock.

### 4. A heuristic for a fact the hardware reports (rule 1)

```cpp
// The pogo UART wire carries only (id, flags, x, y) with no contact area or pressure.
struct PalmFilter {
    // libinput evdev-mt-touchpad.c: DEFAULT_KEYBOARD_ACTIVITY_TIMEOUT_1 (150 ms).
    static constexpr uint64_t kDwtTimeoutMs = 150;
    static constexpr uint64_t kEdgeHoldMs = 200;
    static constexpr int kEdgePercent = 8, kTopExemptPercent = 25, kEscapeMm = 4;
};
```

```cpp
// oneplus-pogo-keyboard.c (erhai-v1.0.2), pogo_kb_report_touchpad(): for an active contact, bit 0
// of the slot flags is set for a confident finger and cleared when the touchpad IC
// classifies the contact as a palm (reported there as MT_TOOL_PALM).
const bool palm = s.down() && !(s.flags & 1);
```

- **What was wrong:** the comment reasons from what the wire lacks, but the flags field it names already carries the touchpad IC's palm classification; the five constants are desktop heuristics tuned for other hardware.
- **What the reference does:** the Linux driver maps bit 0 to `MT_TOOL_FINGER` or `MT_TOOL_PALM`, with no timing or edge heuristic. Earlier releases called the bit not understood; this is why the guide asks for the latest release.

### 5. A special case for one producer (rule 1)

```cpp
const auto x265EncoderInfo = [](const uint8_t *sei, uint32_t len) -> bool {
    constexpr uint8_t uuid[] = { 0x2c, 0xa2, 0xde, 0x09, 0xb5, 0x17, 0x47, 0xdb,
                                 0xbb, 0x55, 0xa4, 0xfe, 0x7f, 0xc2, 0xfc, 0x4e };
    constexpr char prefix[] = "x265 (build ";
    /* ... */
};
// The configuration is accepted only if its extra array is exactly this SEI.
```

```cpp
// ISO/IEC 14496-15, HEVCDecoderConfigurationRecord: numOfArrays arrays of NAL units,
// each tagged with its type. Keep VPS/SPS/PPS and step over any other array;
// the box length bounds the walk.
for (unsigned i = 0; i < numArrays; ++i) {
    if (!readArray(p, end, &type, &nalus)) return false;
    if (type == kVps || type == kSps || type == kPps) keep(type, nalus);
}
```

- **What was wrong:** it admits one encoder's SEI by UUID and version string, so the next encoder, or an HDR10 SEI array, still fails.
- **What the reference does:** the file format lets a parser skip any array it does not need, whatever produced it.

### 6. A fallback mode beside the interrupt path (rule 3)

```cpp
struct IrqPolicy {
  // polled cadence 1 ms; eSCO 7.5 ms / A2DP 20 ms -> 8 ms; idle 50 ms & 64-stray guard.
  static constexpr uint32_t kPollFallbackMs = 1, kIrqActiveWaitMs = 8, kIrqIdleWaitMs = 50, kStormLimit = 64;
  bool enabled = true;   // a boot-arg turns the interrupt off
  bool tripped = false;  // set after 64 interrupts without data: back to polling
  uint32_t waitMs(bool armed, bool active) const
  { return armed && enabled && !tripped ? (active ? kIrqActiveWaitMs : kIrqIdleWaitMs) : kPollFallbackMs; }
};
```

```cpp
// The serial engine raises its interrupt (SPI 461 in the Linux device tree), and the
// Linux driver waits for it with no timeout and no polling mode.
if (!attachInterrupt(kSe6Spi))
    return fail("SE6 interrupt unavailable");
waitForInterrupt();
```

- **What was wrong:** while the device is open the "active" condition is always true, so the 8 ms bound turns the interrupt path into a 125 Hz poll; the boot-arg and the storm limit add two modes nobody tests.
- **What the reference does:** interrupt-driven, with no timeout, no polling fallback and no switch.

### 7. A default-off switch where a hardware fact was needed (rules 2, 3)

```cpp
// native-ufs-gdsc-sleep=1 (default 0): also collapse the UFS GDSCs, keeping RETAIN_FF.
static uint32_t gGdscSleepArg = 0;
/* ... on resume: */
const bool retained = hce == saved.hce && utrlba == saved.utrlba;
hostPowerLog("resume %u: HC sentinel %s", n, retained ? "retained" : "CHANGED");
// execution continues with the root disk either way
```

```cpp
// gcc-sm8750.c declares both UFS GDSCs PWRSTS_OFF_ON: no retention state, so
// collapsing them loses the host controller's context, which Linux restores in its
// UFS power-management path. Until resume does the same, gate the clocks only.
for (const auto &clk : kUfsSleepClocks)
    branchDisable(clk);
```

- **What was wrong:** the switch ships code that is off by default, and when switched on it assumes a retention the clock driver does not declare; a lost context is only logged while the root disk keeps running.
- **What the reference does:** the clock driver says the domain has no retention state; either re-initialise the controller on resume as Linux does, or leave the domain on.

### 8. Compatibility code for older versions (rule 5)

```objc
NSString *path = @"/System/Library/Extensions/NativeAdrenoMetal.bundle";
if (![[NSFileManager defaultManager] fileExistsAtPath:path])
    path = @"/Library/GPUBundles/NativeAdrenoMetal.bundle";
```

```sh
if [ ! -f "$dir/apsd-migrated" ]; then
    /usr/bin/plutil -convert xml1 -o "$dir/offline.xml" "$offline_plist"
    /usr/bin/awk '... drop <string>com.apple.apsd</string> ...' "$dir/offline.xml" > ...
```

- **What was wrong:** the tool and the bundle ship in the same image, so the old path cannot coexist with the new one; the boot script rewrites a property list with `awk` on every start, for state that only older versions left.
- **What the reference does:** state is corrected where it is generated, in the seed; installed users reinstall macOS as the release notes say.

### 9. A test that asserts the configuration it reads (rule 6)

```python
def test_board_adt_product_udid_version(self):
    cfg = tomllib.loads(id_out.read_text())
    self.assertEqual(cfg['adt']['product']['u32']['udid-version'], 2)

def test_retains_fairplay(self):
    self.assertIn('com.apple.driver.FairPlayIOKit', set(self.lines))
```

```text
Validation: on the device, `ioreg -p IODeviceTree -n product` shows udid-version = 2,
and MobileGestalt returns a UniqueDeviceID where it returned NULL before.
The existing link-time readback of the kernel collection already rejects a missing kept bundle.
```

- **What was wrong:** each test reads the value the change just wrote and asserts it, so it passes whether or not the feature works; one feature still failed for a missing crypto selector while its test passed.
- **What the reference does:** the evidence is the consumer — the stock component's behaviour on the device, or a test that runs the code that reads the value.

### 10. A description that claims more than the code (rule 6)

```text
Description: "Tightens the governor cadence with zero extra idle wakeups."
```

```diff
-    unsigned busy[2]{}, task[2]{}, demand[2]{}, sampleMs=100, cpus=0;
+    unsigned busy[2]{}, task[2]{}, demand[2]{}, sampleMs=25, cpus=0;
```

```text
Description: "Shortens the periodic sampling timer from 100 ms to 25 ms (10 to 40 timer
wakeups per second). Idle current, 10 minutes, 3 runs each: before, after, and Ubuntu."
```

- **What was wrong:** the diff quadruples a periodic timer, the opposite of the claim. In another submission the description named a key-wrapping standard that the code, a hash-derived XOR, does not implement.
- **What the reference does:** Linux's `schedutil` acts on scheduler utilisation updates, not on a sampling timer; a change modelled on it needs no period at all, and the description says exactly what the diff does.

### 11. A second implementation of an existing tool (rule 4)

```c
/* Linux arm64 takes the syscall number in x8 and returns the result in x0. */
#define SYSCALL(name, nr, args) \
	extern long sys_##name args; \
	__asm__(".text\nsys_" #name ":\nmov x8, #" #nr "\nsvc #0\nret\n")
SYSCALL(openat, 56, (int, const char *, int, unsigned int));
SYSCALL(mmap, 222, (void *, unsigned long, int, int, int, unsigned long));
/* ... 126 lines in all, to read one retained page */
```

```sh
# The RAM installer already ships BusyBox, whose devmem maps /dev/mem.
value=$(busybox devmem 0x9cb00000 32)
```

- **What was wrong:** `dd` fails on the no-map region, so a new program was written with hand-copied system-call numbers, while the installer image already contained a tool for this and another tool in the repository already mapped `/dev/mem`.
- **What the reference does:** search the image and the repository first, and extend what is there.

### 12. Work done in a layer that does not own it (rule 4)

```cpp
struct TelemetryFilter {
    // EWMA time constant (~45 s) matching Linux power_supply / AppleSmartBattery smoothing.
    static constexpr uint64_t kSmoothTauMs = 45000;
    // CC-to-CV transition at 80 % SOC.
    static constexpr int64_t kCvCutoffMa = 597, kCvStartPercent = 80, kCvHeadMa = 2500;
    // qcom_battmgr.c: reject negative or multi-week stale firmware time estimates (7 days).
    static constexpr int32_t kMaxQbgSeconds = 7 * 24 * 3600;
};
```

```cpp
// The battery firmware reports time-to-empty and time-to-full, and the driver
// already polls them. Publish them as AppleSmartBattery does on a Mac; averaging
// and presentation stay with macOS power management.
battery->setProperty("AvgTimeToEmpty", fw.timeToEmptyMin, 32);
battery->setProperty("AvgTimeToFull", fw.timeToFullMin, 32);
```

- **What was wrong:** a smoothing filter and a charge-curve model were invented in the kernel; one constant cites a file that contains no such value, and the firmware's own estimates went unused.
- **What the reference does:** on a Mac the battery driver publishes the gauge's values and the power-management daemon presents them.

## Examples worth following

### A. Publish the minimal service a stock component waits for

```cpp
// Our provider is the /chosen nub. Publish only the board's SysCfg,
// before notifying clients. There is no flash device or user client.
OSObject *source = provider->copyProperty("syscfg-v2-data");
OSData *data = OSDynamicCast(OSData, source);
bool published = data && setProperty("AppleDiagnosticDataSysCfg", data);
OSSafeReleaseNULL(source);
if (!published)
    return false;
registerService();
return true;
```

A stock framework waited five seconds, on every new browser tab, for a service that a Mac provides. The change publishes that service with data the board already has, in about 30 lines and with no user client, and the description gives timings before and after (about 5 s down to 11–14 ms).

### B. Cite both sides of the contract

```c
// MdeModulePkg/Universal/BdsDxe/BdsEntry.c sets the vendor string in a firmware with BDS; here the launcher is
// in its place. Linux reads it without a check: drivers/firmware/efi/efi.c efi_systab_report_header().
STATIC VOID PublishFirmwareVendor(EFI_SYSTEM_TABLE *SystemTable)
{
    CONST CHAR16 *Vendor = PcdGetPtr(PcdFirmwareVendor);
    SystemTable->FirmwareVendor = AllocateRuntimeCopyPool(StrSize(Vendor), Vendor);
    if (SystemTable->FirmwareVendor == NULL) {
        Log("No memory for the firmware vendor string");
        return;
    }
    SystemTable->Hdr.CRC32 = 0;
    gBS->CalculateCrc32(&SystemTable->Hdr, SystemTable->Hdr.HeaderSize, &SystemTable->Hdr.CRC32);
}
```

The comment names who provides the field in a complete firmware and who reads it without a check, so a reviewer can verify the change against two files. The fix supplies the missing field instead of patching the reader, and the whole change is 24 lines.

### C. A test that reproduces the failure

```cpp
static void testV3BankClaimDuringDma()
{
  Run x(4);
  constexpr uint32_t usbBank = 81, usbGroup = 2, usbCb = (128 + usbBank) * 4096, usbTtbr = 0x1234u << 12;
  x.m->duringDmaAlloc = [](Model &m) {           // another driver claims the bank mid-setup
    m.R(kSmmu + usbCb + vsmmu::kTtbr0Lo) = usbTtbr;
    m.R(kSmmu + usbCb + vsmmu::kSctlr) = 1;
    m.R(kSmmu + vsmmu::s2crOffset(usbGroup)) = usbBank;
  };
  CHECK(x.go() == kOk && x.b->plan.bank == 80);              // video takes another bank
  CHECK(x.m->R(kSmmu + usbCb + vsmmu::kTtbr0Lo) == usbTtbr); // and leaves the USB bank intact
}
```

The fix holds one lock across selecting and programming an SMMU context bank, as the Linux `arm-smmu` driver does. The test injects the exact interleaving behind the bug, so it fails on the old code and guards the invariant rather than restating the configuration.
