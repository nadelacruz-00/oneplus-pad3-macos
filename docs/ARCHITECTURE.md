<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
# 架构

[English](ARCHITECTURE.en.md)

```text
Linux 主机
│  输入：从 Apple 官方获取的 macOS 系统、SDK、KDK，以及本仓源码
│
├─▶ tools/build    构建安装包（仅供自用，不可分发）
└─▶ tools/install  经 USB 写入 macOS 分区
                       │
                       ▼
一加平板 2 Pro 启动
│  原厂引导程序（XBL → ABL，已解锁，不作修改）；原厂 Gunyah 虚拟化层保留在 EL2
│
└─▶ boot_a 第 0 段（Stage 0）
     ├─▶ 原厂 Android 内核（仅含 Android 布局，按请求或充电/recovery 模式进入）
     └─▶ 板级 UEFI → macos_esp 上的 UniXNU 启动菜单（UniXNU.efi）
          ├─▶ Ubuntu：经 Ext4Dxe 从 linux_rootfs 读取内核并移植设备树
          └─▶ macOS：DarwinBoot 从 ESP 分区读取 BOOT.BIN
               └─▶ XNU 内核：Apple 开源内核与本项目补丁，运行于 EL1
                    └─▶ 原生驱动：显示、GPU、存储、触控、手写笔、键盘、Wi‑Fi、音频、传感器、电源、相机
                         └─▶ macOS 桌面

存储分区：Android（16 GiB）│ Linux（可选）│ macOS：ESP · NVRAM · 系统盘
```

## 仓库布局与改动位置

原厂引导链（XBL / TZ / Gunyah → 已解锁的 ABL）保持不变；Gunyah 留在 EL2，因此本系统在 EL1 运行从公开源码构建的 4 KiB 页 XNU 内核。各层代码与改动的归属如下：

| 层 / 改动类型 | 位置 | 边界与说明 |
| --- | --- | --- |
| 板级 UEFI 与启动菜单 | `firmware/` | 板级 UEFI 补丁与 `UniXNU.efi` 启动管理器；原厂 XBL/TZ/Gunyah/ABL 不改动 |
| 引导与设备树 | `boot/` | Stage 0、DarwinBoot 与由板级参数生成 Apple 设备树的代码 |
| 板级参数 | `boards/<板>/board.toml` | 固定地址、GPIO、总线、电压、时序等板级事实的唯一出处，不写成共用代码里的常量 |
| XNU 内核（EL1，4 KiB 页） | `kernel/patches/<xnu 版本>/` | 每个改动放一个按主题命名的补丁，顺序只看 `series` |
| 芯片通用驱动与共用设施 | `drivers/soc/`、`drivers/common/` | `drivers/soc/` 只依赖 SM8750 芯片；跨驱动共用基础设施在 `drivers/common/` |
| 板级器件驱动 | `drivers/board/<板>/` | 只在单块板子上出现的器件驱动 |
| macOS 用户态与项目映像 | `userland/`、`image/` | 用户态工具、图形栈补丁与启动时只读叠加的项目映像 |
| 外部输入与主机工具 | `pins/`、`tools/` | 新增外部输入在 `pins/` 写明 URL、版本与 SHA-256；构建、安装与检查工具在 `tools/` |

硬件地址、时序与上电顺序以本机型的主线 Linux 驱动和设备树为可读说明，不继承厂商或 Android 的人为限制。

## 五平面模块化架构

整机内核、驱动与用户态集成划分为五个单向依赖、边界清晰的模块化架构平面：

| 平面 | 职责边界 | 核心契约与不变量 |
| --- | --- | --- |
| 平面 1：板级契约与引导交接（Board Contract & Boot Handoff） | `boards/<板>/board.toml`、`boot/`、`firmware/` | `board.toml` 是物理地址、GPIO、总线、电压与时序的唯一真源；Stage 0、PMIC SDAM2 跨复位信箱、板级 UEFI / `UniXNU.efi` 与 `DarwinBoot` 生成 Apple 设备树并完成 EL1 交接，不修改原厂 XBL/TZ/Gunyah/ABL |
| 平面 2：内核核心与 Darwin 26 ABI 边界（Kernel Core & Darwin 26 ABI Boundary） | `kernel/patches/<xnu 版本>/` | EL1 4 KiB 页 XNU 内核补丁序列（严格与 `series` 一一对应）；对齐 Darwin 26 / macOS 27.3 系统调用、描述符语义与 IOKit KPI/vtable 边界；调用者鉴权只走 UID 或 entitlement，绝不按进程名或全局沙盒豁免放行 |
| 平面 3：SoC 互连、电源、温控与调度闭环平面（SoC Interconnect, Power, Thermal & Scheduler Closed-Loop Plane） | `drivers/common/`、`drivers/soc/{thermal,power,adsp}/`、`kernel/` | 统一 RPMh 活跃/睡眠 TCS 缓存、PDC 唤醒路由、LLCC 与 Stage-1 SMMU 隔离；基于就绪队列与 QoS 的 CPU/GMU 协同调频、结温/壳温闭环温控与系统热通知桥接、SUPERVOOC/PPS 双泵快充低延迟保持及 `s2idle` 电源轨塌缩 |
| 平面 4：统一图形、显示与多媒体管线（Unified Graphics, Display & Media Pipeline） | `drivers/soc/{gpu,display,dp,video,camera}/`、`userland/{turnip,metal}/` | 围绕四项显式原语协同工作：`FenceTimeline`（单调 64 位栅栏序列、只读共享 memstore 与硬件中断唤醒，禁止驱动无超时 `assert_wait`）、`SwapChain`（硬件 VSync、多管线 DPU 扫描与 HiDPI 缩放）、`GpuVm`（一致性 Stage-1 SMMU 虚拟地址空间与确定性容量回收）、`ZeroCopySurface`（跨 Adreno 830 / Turnip / Metal、DPU 与 Iris VPU 3.5 VideoToolbox 的零拷贝 `IOSurface` 共享） |
| 平面 5：原版用户态集成与零修改策略（Stock Userland Integration & Zero-Modification Policy） | `image/`、`userland/` | `macos` 分区上系统盘里的 Apple 系统卷保持原样只读（只写入卷组字段）；本项目所有框架、守护进程、固件与签名工具统一装入 `BOOT.BIN` 的只读项目映像与信任缓存叠加挂载，通过标准 macOS 服务与属性契约接入原版桌面栈 |

### 去补丁栈化规则

`drivers/` 下全部驱动均为仓内直管 C/C++ 源码，不再以 `.patch` 补丁栈挂载外部驱动仓库；内核集合链接器脚本也已内置于 `tools/build-support/kc/`。保留的少量上游整树导入目录（如 `drivers/common/crypto/`、`image/apfs-tools/`、`userland/metal/NativeMetal/` 与 `userland/metal/macOS-DroidVM/`）在树根通过 `ORIGIN.toml` 写明来源提交，后续直接在源码树内迭代并用 `tools/upstream-diff` 核对上游变动。大型第三方项目 `metal2vulkan` 与 `Mesa` 不收进仓内，本项目对它们的改动分别以 `userland/metal/patches/` 与 `userland/turnip/patches/` 下的补丁序列维护，顺序只看 `series`。所有新增状态机、协议解析、硬件控制与策略逻辑，必须写成 `drivers/` 下独立的 C/C++ 头文件或编译单元，并配备 `tests/host-tests.toml` 中开启 `-Wall -Wextra -Werror` 与 `ASan+UBSan` 的宿主机单元测试。

## 启动方式

| 方式 | 入口 | 用途 |
| --- | --- | --- |
| 临时启动 | 电脑执行 `fastboot boot` | 开发和测试，不写启动分区 |
| 单系统（`macos`） | `boot_a` 写入 `tools/boot-hook.py --no-android` 生成的 Stage 0 + UEFI 入口 | 默认启动 macOS，开机按住音量键打开 UniXNU 菜单 |
| 多系统（`android-macos`、`linux-macos`、`android-linux-macos`） | `boot_a` 写入 `tools/boot-hook.py` 合成的 Stage 0 入口，ESP 运行 `UniXNU.efi` | 统一菜单按默认项、`boot-switch next` 或按键在已装系统间切换 |

需要已解锁 Bootloader、专用 macOS 分区及本地构建的载荷；仅有小型启动镜像还不够。[构建说明](BUILD.md)包含完整依赖和系统卷入口，首次安装从[安装说明](INSTALL.md)开始。

### 临时启动

平板进入 fastboot 后，在电脑执行：

```sh
fastboot -s DEVICE_SERIAL boot /path/to/macos-boot.img
```

默认开发配置五分钟后自动复位，回到已装的系统。`--persistent-data` 从 `macos` 分区上的存储读写整块系统盘。`--esp` 配置从 `macos_esp` 的 `EFI/DARWIN/BOOT.BIN` 读取载荷。

### Stage 0 与统一启动菜单

安装器在主机上用 `tools/boot-hook.py` 生成 `boot_a`（含 Android 的布局用 `--android` 原地保留原厂 Android v4 GKI 内核，不含 Android 的布局用 `--no-android`），先经 `fastboot boot` 临时启动验证默认系统健康，再一次性写入 `boot_a`。日常切换和升级都不再改写 `boot_a`。

开机时 ABL 进入 Stage 0（`boot/stage0/`）：充电和 recovery 模式在含 Android 时直接跳回原厂内核，其余情况检查 PMIC SDAM2 里跨复位保留的一次性请求（`0x50..0x57`）与 SPMI 音量键，默认进入内置 UEFI 和 `macos_esp` 上的 `EFI/UniXNU/UniXNU.efi`。`UniXNU.efi` 读取 `EFI/UniXNU/unixnu.toml`：macOS 由 `EFI/DARWIN/BOOT.BIN` 启动，Linux 由 `Ext4Dxe.efi` 读取 `linux_rootfs` 的 `/boot/erhai/` 并从 ABL 实时设备树移植校准与授权内存，Android 由 Stage 0 在下次复位时直进原厂内核。在系统内通过 `boot-switch next` 设置一次性启动目标，在 Ubuntu 内还可用 `boot-switch list` 与 `boot-switch default` 查看和修改默认项（macOS 内 `macos_esp` 只读，只提供 `next` 与 `clear-attempts`）。

### 启动守卫与回退

常驻系统用 `--reset-after 0` 构建，由内核启动守卫与 Stage 0 计数共同看护：开机 180 秒内 WindowServer 未执行则复位；桌面就绪后 `org.erhai.boot-healthy` 调用 `boot-switch clear-attempts` 清零尝试计数。连续失败时 `UniXNU.efi` 自动优先尝试 `BOOT.PREV.BIN` 与 `UniXNU.prev.efi`，并在菜单停住等待选择。不带 `--reset-after 0` 的构建默认 300 秒后复位。

## 存储

内部存储使用专门建立的三个分区：

| 分区 | 类型 | 内容 |
| --- | --- | --- |
| `macos_esp` | EFI System，FAT32，1 GiB | `EFI/DARWIN/BOOT.BIN`、`VERSION`，以及其他固件和本机校准文件 |
| `macos_nvram` | 项目自定固定 GUID，8 MiB | 预留 NVRAM 分区；安装时清零，当前运行时尚无读写方 |
| `macos` | Apple APFS 类型 | 系统盘的存储，至少 64 GiB（`boards/erhai/board.toml` 的 `macos_gib`）。系统盘按 Apple 的布局：GPT 里一个 ISC 容器（xART、Hardware），一个主容器（System、Data、Preboot、VM，System 和 Data 同在一个卷组）。安装器分两次写入：先写头块清零后的存储（位图和有数据的页），最后单独写头块，中途停下的安装不留下有效的存储；`BOOT.BIN` 只带同样大小的空种子 |

`BOOT.BIN` 包含内核集合、Apple 设备树、系统盘的空种子、项目映像和信任缓存。项目映像装着项目自己的组件，启动时只读叠在项目专属的目录上，所以升级换 `BOOT.BIN` 时它们一起更换，见[构建](BUILD.md#完整桌面构建)。UEFI 按 GPT 类型和 `macos_esp` 名称识别只读窗口，从中读取 `BOOT.BIN`。

写盘安全边界见[参与贡献：来源、数据与存储](../CONTRIBUTING.md#来源数据与存储)，四布局分区分配与不动分区的完整清单见[安装说明](INSTALL.md#准备)。构建产物包含本地取得的 Apple 和原厂组件，不随源码分发。

## 各子系统的实现

| 子系统 | 参照 | 实现 | 代码所在 |
| --- | --- | --- | --- |
| CPU、内存与温度 | macOS: XNU、`IOPlatformExpert`；Linux: `scmi-cpufreq`、`tsens-v2`、`qcom-spmi-adc5-gen3` | 八个 CPU 核心启用；按目标内存图接管可用内存，16 GB 机型约 14.8 GiB（内存图在构建前从本机读出）；Sm8750Thermal 读取硬件温度并按负载调频，保留温度保护 | `kernel/`、`boot/darwin/`、`drivers/soc/thermal/` |
| 系统根卷 | macOS: `IOBlockStorageDevice`；Linux: `ufs-qcom` | 从内部 UFS 读取 macOS 系统 | `drivers/soc/ufs/`、`drivers/common/ramblock/` |
| 显示与图形 | macOS: Metal；Linux: `drm/msm`、Turnip | Adreno 830 GPU 渲染（Turnip，含持久化 `ir3` 磁盘着色器缓存与预编译内置着色器包），原生四路混合 DPU 零拷贝翻转、`DMA4+DMA5` 硬件光标平面与中性色彩矩阵（PCC）；面板扫描实测约 119.876 Hz（不代表应用帧率） | `drivers/soc/gpu/`、`drivers/soc/display/`、`userland/turnip/`、`userland/metal/` |
| 应用 | macOS: XNU、AppKit | arm64 命令行程序与 AppKit 图形应用，包括 ad-hoc 签名应用 | `kernel/`、`image/` |
| 触屏 | macOS: `IOHIDDevice`；Linux: `nt36536` | 控制器初始化、固件通信、原生多点触控 HID 输入及 `erhai-osk` 自动屏幕键盘 | `drivers/board/erhai/touch/`、`userland/osk/` |
| 主动笔 | macOS: `IOHIDDevice`；Linux: `nt36536` | HID 笔输入、压感、倾斜与扫描开关 | `drivers/board/erhai/touch/`、`userland/stylus/` |
| 键盘盖 | macOS: `IOHIDDevice`；Linux: `oneplus-pogo-keyboard`、`hid-magicmouse` | 键盘、媒体键、Caps 状态同步、睡眠停机；每次控制会话打开盖子 MCU 的触控板开关；独立 HID 子设备以 MT2 USB 格式发送五槽绝对触点和机械点击，经 AppleMultitouchTrackpadHIDEventDriver 和 AppleMultitouchDevice 交给 WindowServer 识别手势 | `drivers/board/erhai/keyboard/` |
| Wi‑Fi | macOS: CoreWLAN；Linux: `ath12k` | Sm8750Wifi、WCN7860 固件、supplicant、桌面开关和 CoreWLAN 入网程序；5 GHz WPA2、系统接口关联、DHCP、DNS 与 HTTPS 访问 | `drivers/soc/wifi/`、`userland/wifi-services/` |
| 蓝牙 | macOS: `IOBluetooth`；Linux: `hci_qca` | WCN7860 固件从原厂 `bluetooth_a` 分区加载，经内核 POSIX H4 串口兼容垫片接入原版 `BlueTool` 与 `bluetoothd`（经典蓝牙与 BLE 发现、配对及 A2DP 音频传输） | `drivers/soc/bluetooth/`、`userland/bt-probe/` |
| 声音 | macOS: CoreAudio；Linux: `qdsp6`、`aw88261`、`wcd939x` | 系统原生音频输出、六路 AW88261 功放；ADSP 固件从当前活动槽位的原厂 `modem_a`/`modem_b` 分区只读加载；WCD9390 双麦 48 kHz 双声道录音 | `drivers/soc/adsp/`、`drivers/soc/audio/`、`drivers/soc/audio-output/`、`drivers/soc/audio-input/` |
| 电池与充电 | macOS: `IOPMPowerSource`；Linux: `qcom_battmgr`、`sc8547a` | 系统电量、电源接入与净充放电状态；按来源选择充电通路：原装 SUPERVOOC 与 PPS 经两颗 SC8547A 电荷泵直充，标准 PD 与 QC 固定 9 V，失败时回到 5 V 并退避重试；电芯监督：判满与再充、按温度调整充电电压与电流、过压停充；系统设置的充电上限经 `ErhaiPower` 内的 AppleSMC 端点（只服务 `CHLS` 键）生效：到上限停充、由电源供电，低于上限 5% 后恢复；充电期间保持唤醒 | `drivers/soc/power/`、`drivers/soc/adsp/` |
| 背光 | Linux: `ktz8866` | 系统亮度调节、两颗 KTZ8868 双背光同步与显示熄屏/唤醒 | `drivers/board/erhai/backlight/` |
| 传感器（自动亮度与自动旋屏） | macOS: `IOHIDEventService` | 环境光传感器作为原生 HID 事件服务交给 CoreBrightness 自动调节亮度；加速度计驱动四方向自动旋转与触控坐标同步映射 | `drivers/soc/sensors/`、`drivers/soc/adsp/` |
| 睡眠与唤醒 | macOS: `IOPMrootDomain`；Linux: `pm8941-pwrkey` | `s2idle` 系统深度睡眠（核心电源域断电），电源键唤醒、合上键盘盖熄屏、唤醒后 Wi‑Fi 自动重连；系统安排的定时唤醒暂不生效 | `kernel/`、`drivers/board/erhai/input/`、`drivers/soc/power/` |
| USB-C | macOS: `IOUSBHostFamily`；Linux: `ucsi_glink`、`dwc3` | Type-C UCSI 角色感知与 xHCI 主机控制器借还切换；默认含 CDC-NCM 网络与内核日志，USB 调试 shell、输入注入与 `erhai-bt-probe` 仅 `--development` 启用，见[安全说明](../SECURITY.md) | `drivers/soc/usb/`、`drivers/soc/power/`、`userland/usb-shell/` |
| 视频编解码 | macOS: VideoToolbox；Linux: `qcom/iris` | Iris VPU 3.5 驱动默认接入 VideoToolbox，支持 H.264、HEVC（8/10 位）、VP9、AV1 硬件解码与 H.264、HEVC（8/10 位）硬件编码；Chrome 158 及更早版本由软件解码；`sm8750-video-vt=0` 改回全部软件解码 | `drivers/soc/video/`, `userland/video-service/` |
| 外接显示器 | Linux: `drm/msm/dp`、`phy-qcom-qmp-combo` | 已接入 USB-C 端口状态；尚无实际 DP 链路训练和外屏输出 | `drivers/soc/dp/` |
| 相机 | macOS: CoreMediaIO、AVFoundation；Linux: `qcom/camss`、`sc1300cs`、`sc820cs` | 前摄以 CoreMediaIO 扩展（`ErhaiCameraExtension`）注册为系统摄像头，任何应用可用，30 fps，抗 50/60 Hz 频闪；`ErhaiCamera.app` / `erhai-camera` 前后摄固定焦点 PNG 抓帧；后摄不进系统，不含自动对焦 | `drivers/soc/camera/`、`userland/camera/`、`userland/camera-extension/` |
| 手电筒 | Linux: `leds-qcom-flash` | 后置闪光灯第一组 LED 以额定的 500 mA 常亮（本机第二组 LED 硬件开路），开灯时按模块温度降额；`erhai-torch` 命令行控制 | `drivers/soc/torch/`、`userland/torch/` |

## 名字的来历

一加平板 2 Pro 的代号是 `erhai`，SM8750 / Adreno 830 芯片通用驱动统一用 `Sm8750` / `sm8750-`（或 `Adreno830`）前缀；本机专属板级模块、固件加载器与用户态工具统一用 `Erhai` / `erhai-`（或 `Ufs*`）前缀。

早期版本中部分驱动借鉴了同为 SM8750 平台的小米平板 8 Pro 移植 [UniXNU-xiaomipad8pro](https://github.com/lenzhang/UniXNU-xiaomipad8pro)（代号 `piano`）。随着全部驱动转为仓内直管源码，全仓内核扩展、启动参数、sysctl、USB 调试标识与 Metal 缓存路径已统一收敛为 `Sm8750*`/`Erhai*`，历史 `Piano*` 代码前缀已清理；外部来源与许可统一记录在 [NOTICE](../NOTICE)。

### 分层命名规范

- **SoC 通用代码**：所有 SM8750 / Adreno 830 芯片级目录、类、Bundle、sysctl 与启动参数统一采用 `Sm8750*` / `Adreno830*`（或 `sm8750_*` / `adreno830_*`、`sm8750-*`）命名。
- **板级与用户态**：所有一加平板 2 Pro 专属板级驱动、固件加载器与命令行/图形工具统一采用 `Erhai*` / `erhai-*` / `Ufs*` 命名。
- **macOS 原生接口**：原版 macOS 组件按名称匹配的 IOKit personality、服务属性或系统类名（如 `AppleSmartBattery`）按系统契约保持不变。
- **禁止残留旧前缀**：全仓源码、内核补丁、启动参数与构建脚本中禁止引入或残留 `Piano*` / `piano-*` 代码标识。
