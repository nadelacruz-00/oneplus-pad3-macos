<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
# 贡献示例

[English](contributing-examples.en.md)

下面每一对都取自本项目收到的 PR，只保留说明问题的几行；描述被省略代码的注释是我们加的。第一段是提交的写法，第二段是参照的做法或最终合入的写法。规则编号对应[设计规则](../CONTRIBUTING.md#设计规则)。数值和标识符来自本仓库；要在自己的改动里认出的是其中的模式。

这些提交多数也带有有价值的部分——一张正确的寄存器表、一个真实的根因、一组此前没人做过的测量——这部分已合入或记功。下面这些模式，是其余部分无法合并的原因。

## 被重写的模式

### 1. 在不保存数据的介质上表决（规则 1）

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

- **问题：** 记录仍放在复位期间会衰减的内存里；23 份副本加上按一台设备一次测量拟合的容错位数，是用概率代替一条硬件事实。
- **参照的做法：** 需要跨复位的状态放在复位期间保持供电的存储里；本仓库已有通往这块存储的通路。

### 2. 在已经重试的调用外面再套一层重试（规则 1、2）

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

- **问题：** 已有一层重试，外面又套一层；500 ms 是 Linux 驱动的断连静默超时，不是重试间隔。把它再用作释放阈值，停顿半秒的三指拖拽也会被切断。
- **参照的做法：** 重试只在握手内部；只有在接收出错且 250 ms 没有触控包之后才释放触点。

### 3. 注明了出处，值和位却与出处不同（规则 2）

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

- **问题：** 注释引对了文件，超时却是驱动的五倍；“已关断”被写成“上电完成位为 0”，而不是“掉电完成位为 1”；三个驱动各自带着一份这样的轮询。
- **参照的做法：** `gdsc.c` 轮询 BIT(15)，最多 2000 µs；可投票的 GDSC 关断时不轮询，只延时 500 µs；`clk-branch.c` 对分支时钟最多等 200 µs。

### 4. 硬件已经报告的事实，却用启发式去猜（规则 1）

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

- **问题：** 注释从线上“缺什么”出发推理，可它列出的 flags 字段里已经带着触控板芯片对手掌的判定；五个常数来自为别的硬件调过的桌面启发式。
- **参照的做法：** Linux 驱动按位 0 报告 `MT_TOOL_FINGER` 或 `MT_TOOL_PALM`，没有任何时间或边缘启发式。更早的版本写的是“这一位含义未明”，所以指南要求读最新版本。

### 5. 只针对某一家的特判（规则 1）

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

- **问题：** 按 UUID 和版本字符串只放行一家编码器的 SEI，换一家编码器或遇到 HDR10 的 SEI 数组仍然失败。
- **参照的做法：** 文件格式允许解析器跳过任何不需要的数组，不论它由谁生成。

### 6. 在中断路径旁边加一个回退模式（规则 3）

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

- **问题：** 设备一打开，“活跃”条件就恒为真，8 ms 的上限把中断路径变成了 125 Hz 的轮询；启动参数和风暴阈值又多出两个没人测的模式。
- **参照的做法：** 由中断驱动，没有超时、没有轮询回退，也没有开关。

### 7. 该查清硬件事实的地方，放了一个默认关闭的开关（规则 2、3）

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

- **问题：** 开关让一段默认不运行的代码进了发布；打开后又假定了时钟驱动并未声明的保持能力，上下文丢失时只打一行日志，根盘照常运行。
- **参照的做法：** 时钟驱动写明这个电源域没有保持态；要么像 Linux 一样在唤醒时重新初始化控制器，要么不折叠这个域。

### 8. 为旧版本写的兼容代码（规则 5）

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

- **问题：** 这个工具和 bundle 出自同一个映像，旧路径不可能与新路径并存；启动脚本每次开机都用 `awk` 改写属性列表，只为服务旧版本留下的状态。
- **参照的做法：** 在生成状态的地方（种子）改正；已安装用户按发布说明只重装 macOS。

### 9. 测试断言的是它自己读到的配置（规则 6）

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

- **问题：** 每个测试都读出改动刚写入的值再断言它，功能好不好都会通过；其中一个功能因缺少一个加密 selector 仍然失败，它的测试却是通过的。
- **参照的做法：** 证据落在使用方：原版组件在设备上的行为，或一个运行了读取这个值的代码的测试。

### 10. 描述说得比代码多（规则 6）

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

- **问题：** diff 把一个周期定时器的频率提高到四倍，与描述正好相反。另一份提交的描述写了一个密钥封装标准，而代码实际是哈希派生后异或，并未实现它。
- **参照的做法：** Linux 的 `schedutil` 随调度器的利用率更新动作，不靠采样定时器；照它做的改动根本不需要周期。描述只写 diff 实际做了什么。

### 11. 已有工具的第二份实现（规则 4）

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

- **问题：** `dd` 读 no-map 区域失败，于是另写了一个手抄系统调用号的程序；而安装器映像里本来就有做这件事的工具，仓库里另一个工具也早已映射过 `/dev/mem`。
- **参照的做法：** 先在映像和仓库里找，在已有的东西上扩展。

### 12. 在不拥有这项职责的层做事（规则 4）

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

- **问题：** 在内核里自创了平滑滤波和充电曲线模型；其中一个常数引用的文件里并没有这个值，而固件自己的估计值没有用上。
- **参照的做法：** 在 Mac 上，电池驱动发布电量计的值，由电源管理守护进程负责呈现。

## 值得效仿的例子

### A. 发布原版组件在等的那个最小服务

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

一个原版框架在每次打开浏览器新标签页时，都要为一个 Mac 上本就存在的服务等五秒。改动用板上已有的数据发布这个服务，约 30 行，没有 user client，描述里给出了改动前后的耗时（约 5 s 降到 11–14 ms）。

### B. 写明契约的两端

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

注释写明了完整固件里由谁提供这个字段、谁在不判空的情况下读取它，审查者对照两个文件就能核实。改动补上缺失的字段，而不是去改读取方；整个改动 24 行。

### C. 能复现故障的测试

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

修复像 Linux `arm-smmu` 驱动一样，在选择和编程 SMMU 上下文 bank 的整个过程中只持一次锁。测试注入了导致故障的那个交错时序，所以在旧代码上会失败；它守的是不变式，而不是把配置复述一遍。
