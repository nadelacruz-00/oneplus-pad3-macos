<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
# AI Agent 安装、升级与恢复执行契约（OPD2413）

本文件专门写给协助用户在**一加平板 2 Pro（OPD2413）**上构建、全新安装、无损升级或恢复原生 macOS 的 AI 编程助手。请按状态机顺序执行；每一步都有前置条件与停止条件，不得跳过预览，不得自行发明命令或擅自覆盖备份。

配套完整参考文档：[安装、升级与恢复](INSTALL.md) · [构建说明](BUILD.md) · [常见问题](FAQ.md)

---

## 状态 0：交互式预检（未收齐回答前禁止改盘）

在运行任何会触碰平板或写入磁盘的命令前，必须先逐项询问用户并取得明确答复：

1. **操作目标（四选一）**
   - `fresh`：首次全新安装，或更换系统卷/分区方案（**会清空整台平板 Android、Linux、macOS 的全部用户数据**）
   - `update`：在系统盘相同的版本之间无损升级（保留 `macos` 分区上系统盘里的全部文件与设置、Android、Linux 及现有分区表；系统盘本身变化时不能升级，须备份后重新安装；若 `stage0` 或板级 UEFI 有变化会自动重挂并校验 `boot_a`）
   - `keep`：保留 Android 和 Linux（连同数据与分区表项），只重装 macOS；用于 `update` 不能升级的情况（**会清空 macOS 上的全部文件与设置**）
   - `recover`：查看状态 `inspect`、中断后续跑 `resume`、回退升级或恢复原厂 Android `restore-android`
2. **平板硬件规格**
   - 型号确认：必须是国内版一加平板 2 Pro（`OPD2413`，且 Bootloader 已解锁、当前活动槽为 A 槽；刷了海外版 OxygenOS、项目号为 24976 的同一台平板也可以；海外版 OnePlus Pad 3 原机未经实测）
   - 存储容量：`512 GB`（默认）或 `256 GB`（或实测 GPT 总扇区数 `--disk-sectors`）
   - 内存容量：`12 GB` 或 `16 GB`（`8 GB` 暂不支持）
3. **系统布局 `--layout`（`update` 时必须与当前已装布局完全一致）**
   - `macos`：仅 macOS（`userdata` 留 16 GiB 占位）
   - `android-macos`：Android + macOS 双系统
   - `linux-macos`：Ubuntu + macOS 双系统
   - `android-linux-macos`：Android + Ubuntu + macOS 三系统
4. **自定义分区大小（仅 `fresh` 全新安装可选；`keep` 时必须与当初安装用的值相同）**
   - 是否保留默认值：默认 Android `userdata` 为 `16 GiB`；含 Linux 时剩余空间与 macOS 对半平分（Linux 系统固定 `60 GiB` + 其余作 `linux_data`）。
   - 如需调整：询问用户 `--android-gib <GiB>`（>= `16`）和/或 `--linux-gib <GiB>`（>= `68`，其中 `60 GiB` 固定给 `linux_rootfs`），剩余空间自动分配给 `macos`（仍须保留足够空间，过小会被安装器拒绝）。
5. **主机与路径**
   - 构建与安装主机（构建需 x86_64 Linux，>=8 核 CPU、Docker、`/dev/kvm`、支持稀疏文件且约 70 GiB 空闲空间；安装本身只需 Linux/macOS + Python >= 3.11 + `fastboot`）
   - Apple 输入目录 `--inputs`（含 `iPhoneOS26.5.sdk/`、`MacOSX26.1.sdk/`、`Kernel_Debug_Kit_26.5.2_build_25F84.dmg`，可选 `erhai-memory.json`）
   - 构建输出目录 `--output` 与私有工作/备份目录 `--work`（**必须放在仓库之外，且每次安装/升级不要复用旧全新安装的 `--work` 覆盖原有 `backup/`**）
   - 若为 `update` 且此前曾装过本仓库版本，是否还保留原有旧安装包目录（供万一需要用旧包回退）
6. **破坏性二次确认**
   - 若操作为 `fresh` 或 `restore-android`，**必须显式列出将擦除全部用户数据**，等待用户明确回复“确认清空并继续”后才可传入 `--erase-android`。
   - 若操作为 `keep`，**必须显式说明 macOS 上的文件与设置会清空**、Android 和 Linux 保留，等待用户明确确认后才可传入 `--execute`；`keep` 不接受 `--erase-android`。

---

## 状态 1：环境检查与序列号确认

在仓库根目录执行：

```sh
# 1) 确认平板处于 bootloader fastboot（禁止在 fastbootd 下刷机）
fastboot devices
export DEVICE_SERIAL=<实际序列号>

# 2) Linux 安装主机确认 udev 规则已装入（若已有可跳过）
test -f /etc/udev/rules.d/70-onepluspad-2pro-macos-installer.rules || {
  sudo install -m 644 tools/installer/70-onepluspad-2pro-macos-installer.rules /etc/udev/rules.d/
  sudo udevadm control --reload
}

# 3) （可选）若已有安装包且不确定平板当前状态，先做只读 inspect（不改任何内容）
python3 tools/install inspect --serial "$DEVICE_SERIAL" --installer-image /path/to/installer.img
```

- 如果构建主机还没拿到 `erhai-memory.json`，`tools/build bundle --serial "$DEVICE_SERIAL"` 会在构建早期自动用 RAM 安装器读取一次并存入 `--inputs/erhai-memory.json`，随后自动回到 fastboot。
- 如果在 256 GB 或非标准分区磁盘上运行，先用只读预检模式检查所需大小，不要手动修改 GPT。

---

## 状态 2：构建安装包（`tools/build bundle`）

先加上 `--dry-run` 检查主机工具、Docker 权限、磁盘剩余空间与 Apple 输入校验值（不满足会一次性全部列出）：

```sh
tools/build bundle \
  --inputs /path/to/inputs \
  --output /path/to/build \
  --layout <LAYOUT> \
  --serial "$DEVICE_SERIAL" \
  [--disk-gib 256|512 | --disk-sectors <LBA_COUNT>] \
  [--android-gib <GIB>] \
  [--linux-gib <GIB>] \
  --dry-run
```

检查无误后去掉 `--dry-run` 正式构建。构建完成后安装包位于 `/path/to/build/bundle-<LAYOUT>`。

> [!IMPORTANT]
> - 切勿为日常使用平板加上 `--development`（会开启无认证 USB root shell，仅用于本地开发调试，日常使用切勿开启）。
> - 构建产物含 Apple 系统文件及受许可约束的链接镜像，始终保留在用户本地，严禁上传或分发。

---

## 状态 3A：全新安装（`fresh`）

> 适用场景：初次安装、跨版本变更系统卷大小、或改变分区表/系统布局。**会清空全部用户数据。**

### 第 1 步：只读预览（必须执行并向用户展示规划摘要）

```sh
python3 tools/install \
  --serial "$DEVICE_SERIAL" \
  --bundle /path/to/build/bundle-<LAYOUT> \
  --layout <LAYOUT> \
  --work /path/to/private-install \
  [--android-gib <GIB>] \
  [--linux-gib <GIB>]
```

- 核对输出的机型、内存表摘要、新 GPT 分区表计划（特别是 `userdata`、`linux_*`、`macos` 大小）。
- 如果平板的 `boot_a` 之前已经装过修改版内核或仅剩 macOS，但本次选择了含 Android 的布局，需要额外传入原厂三件套备份 `--android-backup /path/to/original-android`。

### 第 2 步：在用户确认后执行安装

```sh
python3 tools/install \
  --serial "$DEVICE_SERIAL" \
  --bundle /path/to/build/bundle-<LAYOUT> \
  --layout <LAYOUT> \
  --work /path/to/private-install \
  [--android-gib <GIB>] \
  [--linux-gib <GIB>] \
  --erase-android
```

- 若安装含 Linux 的布局（`linux-macos` / `android-linux-macos`），安装完成后按终端最后打印的指引部署 `tools/boot-switch/linux/install` 并刷入 `linux_rootfs` 与 `linux_data`，全程**不要再手刷 `boot_a`**。
- 若需安装完成后首次启动直接进入指定系统，可追加 `--next-boot macos|linux|android`。
- 安装器默认账号 `erhai` / `yzddmr6`，安装完成后请提醒用户使用 `passwd` 修改密码，并妥善保管整个 `--work` 目录。

---

## 状态 3B：无损原地升级（`update`）

> 适用场景：将已安装的 `0.8.2` 或 `0.9.x` 升级到同系统卷基线的新版本（例如 `0.10.0`），**保留 macOS 系统卷、个人文件、设置、Android 和 Linux 分区**。

### 第 1 步：只读预览并确认兼容性

```sh
python3 tools/install update \
  --serial "$DEVICE_SERIAL" \
  --bundle /path/to/build/bundle-<LAYOUT> \
  --work /path/to/private-update
```

预览会自动检查并打印：
- 当前与新版本的版本号、项目映像 `project_sha256`、`root_code_sha256`、`root_inputs_sha256` 与 `data_bytes`；
- 是否需要同步无损重挂 `boot_a`（当新包 `stage0` 或板级 UEFI 与机上 `boot_a` 不一致时提示）；
- 若新包的系统卷代码或 `data_bytes` 与本机不匹配，或 `boot_a` 缺少统一 Stage 0，安装器会在这一步直接拒绝并退出，零写入。

### 第 2 步：执行升级

```sh
python3 tools/install update \
  --serial "$DEVICE_SERIAL" \
  --bundle /path/to/build/bundle-<LAYOUT> \
  --work /path/to/private-update \
  --execute
```

执行流程：
1. 先把 ESP 上将被替换的文件（以及旧 `boot_a.img`，如有变化）备份到 `--work/update-backup/<时间戳>/`；
2. 若缺失传感器包则尝试提取生成；
3. 轮转旧 `BOOT.BIN` / `UniXNU.efi` 为 `.PREV`，原子写入新版文件（不修改用户已定制的 `EFI/UniXNU/unixnu.toml`）；
4. 若 `stage0` 或板级 UEFI 发生变化，自动在主机用原 `boot_a` 内核（含 Android 时保留原厂 Android 内核）重挂生成新版 `boot_a`，先将 RAM 安装环境停泊进 `boot_a`，再用 `fastboot boot` 临时试跑新版 `boot_a` 并校验 PMIC SDAM2 启动守卫计数清零，验证通过后再写入 `boot_a` 并做全分区 SHA-256 读回核对；试跑或读回失败会自动回滚 ESP `.PREV` 与原 `boot_a`。

---

## 状态 3C：保留 Android 和 Linux，只重装 macOS（`keep`）

> 适用场景：`update` 因系统盘变化而拒绝，用户要保留 Android 和 Linux。**清空 macOS 上的全部用户数据，不擦 `userdata`、`metadata` 和 `linux_*`。**

### 第 1 步：只读预览

```sh
python3 tools/install \
  --serial "$DEVICE_SERIAL" \
  --bundle /path/to/build/bundle-<LAYOUT> \
  --layout <LAYOUT> \
  --work /path/to/private-install \
  --keep-android-linux \
  [--android-gib <GIB>] \
  [--linux-gib <GIB>]
```

- `<LAYOUT>` 必须与已装的一致（有没有 Android 要与 `boot_a` 一致，不一致时安装器拒绝）；当初安装传过 `--android-gib`/`--linux-gib` 的，传同样的值，安装包也要用同样的参数构建。
- 没有 Linux 的布局（`android-macos`、`macos`）没有 `erhai-switch` 存档，必须加 `--android-backup /path/to/original-android`（这台平板原厂的 `boot_a.img`、`init_boot_a.img`、`vendor_boot_a.img`）。
- 预览会读 ESP：显示保留本机身份与用户的 `unixnu.toml`。报 `The ESP has no …IDENTITY.BIN` 或 `holds an unreadable …` 时已拒绝且零写入，通常是上一次 `keep` 在写回身份前中断：改用那次的 `--bundle`、`--work` 运行 `resume … --execute`，不要换新 `--work` 重跑。
- 预览里的分区应与平板现有的完全一致（显示 `GPT unchanged`），且没有 `erase userdata`/`erase metadata`。安装器报 `Keeping Android and Linux needs partition …` 时表示该分区会移动，已拒绝且零写入：核对分区大小参数，不要改用 `fresh` 除非用户同意清空全部数据。

### 第 2 步：在用户确认后执行

在上一步命令后追加 `--execute`。安装器照常先备份分区表和启动分区（含 Linux 时从 `erhai-switch` 存档取原厂 Android 三件套），并从 ESP 读出本机身份与用户的 `unixnu.toml`（与 `update` 相同），再改分区表、刷写系统盘（先存储后头块）、ESP 与 NVRAM，把身份与菜单配置写回；`boot_a` 已带新包的 `stage0` 与板级 UEFI 时不写，否则按升级的方式停泊、临时试跑、写入并读回。结束时不打印重刷 Linux 的指引，也不要去重刷。

---

## 状态 4：中断续跑、回退与恢复 Android

| 当前情况 | 执行动作 |
| --- | --- |
| 升级后开不了机或出现新回归 | 先连续失败触发看门狗自动回退 `.PREV`；或进 fastboot 用**旧版本安装包**再执行一次 `tools/install update ... --execute` |
| 全新安装写盘前失败、`boot_a` 尚在 RAM 安装器且 GPT 未改 | 刷回主机备份：`fastboot -s "$DEVICE_SERIAL" flash boot_a /path/to/private-install/backup/current/boot_a.img && fastboot -s "$DEVICE_SERIAL" reboot` |
| 全新安装改表后中断（终端提示已改 GPT） | **不得重新跑 `install`**，须使用完全相同的 `--bundle` 和 `--work` 运行 `python3 tools/install resume --serial "$DEVICE_SERIAL" --bundle ... --work ... --erase-android` |
| 只重装 macOS（`keep`）中途停下 | 使用完全相同的 `--bundle` 和 `--work` 运行 `python3 tools/install resume --serial "$DEVICE_SERIAL" --bundle ... --work ... --execute`，不擦 Android 与 Linux。写 `macos_esp` 时中断的，菜单进不去，Android 和 Ubuntu 也要等 `resume` 做完才能进，数据不丢 |
| 需要彻底退回原厂 Android | 使用首次安装保留的 `backup/` 运行 `python3 tools/install restore-android --serial "$DEVICE_SERIAL" --installer-image /path/to/installer.img --backup /path/to/private-install/backup --erase-android` |

---

## Agent 红线清单（任何情况均严禁违反）

1. **严禁**对用户运行 `fastboot erase boot_a`（本机型 ABL 在 `boot_a` 缺少 AVB footer 时拒绝 `fastboot boot`，会卡死恢复链路）。
2. **严禁**在 `fastbootd` 模式下刷写或运行安装器，必须确认处于 bootloader fastboot。
3. **严禁**手工向 `macos` 直接刷入 `disk.img`（`macos` 里是系统盘的存储，只能由安装器先写安装包里的 `disk.sparse`、再写 `disk-header.sparse`）。
4. **严禁**未经只读预览直接传递 `--erase-android` 或 `--execute`。
5. **严禁**手工猜测或直接用 `sgdisk` 替用户改分区，所有分区调整必须通过 `tools/install` 及其参数 `--disk-gib` / `--disk-sectors` / `--android-gib` / `--linux-gib` 完成。
6. **严禁**跳过交互式确认，尤其是会抹除数据的 `fresh` 安装与 `restore-android`。
