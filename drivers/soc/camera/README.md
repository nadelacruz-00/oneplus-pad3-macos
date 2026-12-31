<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
[English](README.en.md)

# 相机组件

接收通路不认识具体的传感器，传感器是数据，分在三处：

- **芯片**：`SensorChip.h` 的 `SensorChip` 是通路要知道的全部：编号、主时钟、三路电源的先后与等待、画面尺寸、行数、链路频率、颜色排列、曝光与增益的范围，加上配置和写曝光增益两个函数。上电、认芯片、开始、停止、断电的次序只有 `SensorDevice` 一份。`SmartSens.h` 描述 SC1300CS 与 SC820CS；只有某块板子用的芯片，头文件放板级驱动目录的 `camera/`。
- **接线**：`board.toml` 的 `[camera]`，见[集成说明](INTEGRATION.md)。
- **镜头模组**：板级驱动目录 `camera/CameraOptics.h` 里的 `kCameraOptics`，每颗一行，含颜色矩阵和暗角表。用户态列出的相机就是这张表里的。

CSIPHY 的电源也供别的 PHY，只开不关；传感器电源按相反的次序撤回，只撤回本驱动的投票。

`ErhaiCameraIsp.h` 在 `CameraIsp.h` 的基础原语之上，向相机应用、CLI 与 CoreMediaIO 扩展提供同一套实时 RAW10 软件 ISP：暗角校正、转正、增益自适应去马赛克、白平衡、色彩校正、色调曲线及 420v 去噪。传感器保持原生读出，不镜像不翻转。每帧带的 `turn` 是画面还要顺时针转几个 90° 才正，由安装角（`mount`）和重力方向算出，与屏幕转没转无关；放平时保持上一次的。

暗角校正在减黑电平之后、白平衡之前，在传感器自己的坐标里做。`CameraShading.h` 是原厂相机调校里的增益表，由 `shading-tables.py` 写出：日光一张，原厂在白炽灯下另有一张时再加一张，按白平衡在两张之间插值。光线越暗校正越弱，免得把四角的噪点一起放大；减弱的程度按原厂的亮度指数和分档。增益表对应传感器的整个视野，换传感器模式时要改 `CameraOptics.h` 里的 `outside`。

```sh
python3 shading-tables.py OPD2413_11.C.34_1340_202607031844 CameraShading.h \
    rear=com.qti.tuned.erhaimain.bin front=com.qti.tuned.erhaifront.bin
```

`Sm8750Camera.cpp` 将这些组件接入 CAMSS、CCI/软件 I²C、SPMI、SMMU 和 UserClient。板级参数由 `board-header.py` 从传入的 TOML 生成。完整构建和系统卷接线见 [集成说明](INTEGRATION.md)。

`camera_host.cpp` 覆盖 L1–L4、两种主时钟、转正的方向、故障下电、共享轨保持、SMMU 写锁和 UserClient 帧租约；`camera_sensor_host.cpp` 单独验证上下电次序、传感器表、增益编码、Bayer 相位和旋转。

```sh
make -j4 test OUT=/path/to/output PACKAGE=/path/to/pinned/package BOARD=/path/to/board.toml
```

`CameraIsp.h` 和 `Sm8750CameraABI.h` 源自 UniXNU，许可证为 BSD-2-Clause-Patent，版权声明见 `LICENSE`。SmartSens 寄存器数据与控制编码按 Linux 来源保留 GPL-2.0-only 及原作者声明；不能把这些文件重新标成 BSD。
