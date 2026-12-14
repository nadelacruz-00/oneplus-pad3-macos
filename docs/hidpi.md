<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
# 内置屏幕 HiDPI 缩放

[English](hidpi.en.md)

内置 13.2 英寸面板（CSOT XN242，物理分辨率 3392×2400，120 Hz）保持内置显示器身份（`native-gop-display-builtin=1`），保留系统亮度滑块与「显示器」设置中的「更大字体／默认／更多空间」缩放图标。

## 档位与默认设置

所有档位均使用 macOS 原生 2× Retina 绘制密度（`backingScaleFactor = 2.0`），GPU 按下表的后备画布尺寸合成桌面，再由 DPU 的四条 VIG/QSEED4 管线缩放到 3392×2400 面板扫描输出；面板物理时序固定不变。

| 缩放比例 | 逻辑桌面 | 2× GPU 画布 | 呈现方式 |
| --- | --- | --- | --- |
| 150% | 2261×1600 | 4522×3200 | QSEED4 硬件缩小（列表可选） |
| 175% | 1938×1371 | 3876×2742 | QSEED4 硬件缩小（图标：更多空间） |
| 200%（默认） | 1696×1200 | 3392×2400 | 1:1 原生零拷贝直扫（图标：默认） |
| 225% | 1508×1067 | 3016×2134 | QSEED4 硬件放大（图标） |
| 250% | 1357×960 | 2714×1920 | QSEED4 硬件放大（图标：更大字体） |

- **点距换算**：`NativeGopDisplay::get_dot_pitch` 按精确的 `25.4 mm/in` 计算 274 mm 宽面板的像素密度为 `314 DPI`。这使得 175% 档位的有效逻辑密度（约 `179.7 DPI`）低于 macOS 27 原生推荐组件的 `180 DPI` 过滤上限，完整保留四个推荐图标（250% → 225% → 200% → 175%），150% 位于「显示所有分辨率」列表中。
- **覆盖配置随项目镜像提供**：构建时 `tools/build-support/desktop.py` 从 [boards/erhai/board.toml](../boards/erhai/board.toml) 的 `[display.panel]` 与 `[display.hidpi]` 生成覆盖文件，放在项目镜像的 `/opt/erhai/share/Displays/Contents/Resources/Overrides/DisplayVendorID-610/DisplayProductID-8750`；每次开机 `image/project-links.sh` 在 `/Library/Displays/Contents/Resources/Overrides/DisplayVendorID-610/DisplayProductID-8750` 建立指向它的符号链接。每次升级都随启动包带上最新的档位，不改动 Data 卷的其余内容，也不遮挡该目录下的其他覆盖文件；无需在平板上手工运行安装脚本。
- **内置显示器身份**：macOS 27 `SkyLight.framework` 的内置面板路径将 `ProductAttributes.ProductID` 解析为小端 ASCII `"A"` 加十进制数字；驱动对内置屏发布 `"A34640"`（对应 `0x8750 = 34640`），使系统加载上述覆盖文件，外接屏分支保持数值型 EDID 产品号不变。

## 硬件缩放与时钟余量

- **相位连续切分**：四条源分割管线（`VIG0..VIG3`，每条输出 `848×2400`）共享同一条 21 位全局相位进度计算各自的起始像素、取样宽度与初始相位，消除左右分片接缝。
- **板级派生上限与窗口**：构建脚本 `drivers/soc/display/dpu/board-header.py` 从 `board.toml` 的最大档位（150%，`4522×3200`）按 128 像素对齐导出最大源尺寸 `4608×3200`，并据此将 DPU SMMU 的四个表面映射窗口定为每个 `64 MiB`（末尾保留 4 个零页保护页）。
- **寄存器缓存与默认 200% 不变性**：启动时捕获引导程序的未缩放寄存器快照。默认 200% 档位不写任何 QSEED 寄存器，翻页与合成路径与未启用缩放时完全一致；非原生档位仅在几何尺寸变化、面板唤醒或回退时更新 QSEED 寄存器，同尺寸换缓冲的 QSEED 写入次数为 0。
- **DPU 核心时钟余量**：引导程序将 `DISP_CC_MDSS_MDP_CLK` 固定在 SM8750 最高工作点 `575 MHz`（`disp_cc_pll0 = 1725 MHz` 三分频，MMCX `NOM_L1`）。按主线 Linux [linux-sm8750](https://github.com/yzddmr6/linux-sm8750) `dpu_plane.c`（`_dpu_plane_calc_clk`）与 `dpu_core_perf.c`（`clk_inefficiency_factor = 105`）计算，150% 竖直缩小（`src_h = 3200 → dst_h = 2400`，`dst_w = 848`，`vtotal = 2658`，`120 Hz`）的单管线时钟需求为 `360.64 MHz`（含 5% 裕量后 `378.67 MHz`），低于 `575 MHz`，具备 `34.1%` 余量。

## 回退路径与截图诊断

- **可见的 CPU 回退**：当 `Sm8750Dpu` 拒绝某一帧或因硬件故障停用零拷贝翻页时，`NativeGopDisplay` 计数 `hardware-scale-refusals`，立即用多线程整数双线性插值将缩放帧（及独立光标层）合成到启动帧缓冲并切回扫描输出，同时清除 `fUnfinished`，保持桌面可见且不在后续 VBL 上空转重试失败的 `dpuFlip`。GPU 栅栏超时未就绪的帧在栅栏退休后仍恢复到 QSEED 硬件直扫。
- **状态计数与截图**：硬件直扫的缩放帧累加 IORegistry 属性 `frames-dpu-scaled`。`gop-shot`（`machdep.native_gop_display_shot`）在所有 HiDPI 档位下均可使用：零拷贝直扫时返回 QSEED 缩放前的完整源帧并在 `GopShotHeader` 中填入源帧宽高（例如 150% 下为 `4522×3200`），翻页并发时保留 `GOP_SHOT_FLAG_FLIPPED` 标记。
