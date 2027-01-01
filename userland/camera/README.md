<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
[English](README.en.md)

# Erhai Camera 客户端

AppKit 窗口提供前后摄切换、实时帧预览和保存 PNG 到 `~/Pictures`。CLI 要用 root 运行（`sudo erhai-camera`），因为这条路径上 macOS 不询问相机权限；它支持 `--probe`、`--rear PNG`、`--front PNG`、`--frames N`、`--lens 0-1023`；`--frames` 取 N 帧后保存最后一帧，后摄自动对焦，`--lens` 改为把镜头固定在给定位置。`--probe` 依次启动两颗摄像头各取一帧，会打开传感器，不是只读寄存器探查。

客户端依赖 Sm8750CameraUserClient ABI 3。取景采用相机提交帧的速度，不用界面定时器制造重复帧；30 fps 需要内核接收链与传感器达到该帧率。

Linux 构建环境须提供 `CC`（Clang）、`LD`（容器内原生 `ld64-957.1` Mach-O 链接器）、`SDK`（macOS SDK 路径）和 `SIGNER`（rcodesign）。编译和链接均使用 arm64e。

```sh
python3 build.py /path/to/output
python3 trust.py base.trustcache /path/to/output/install merged.trustcache
```

构建生成 `install/usr/local/bin/erhai-camera` 与 `install/Applications/ErhaiCamera.app`，都采用 ad-hoc 签名，只有 App 带 `org.erhai.camera.client` entitlement。常规 `desktop` / `bundle` 构建会将二者装入 `BOOT.BIN` 的只读项目映像并随 `tools/install update` 升级（见[升级](../../docs/INSTALL.md#升级)）；上述独立脚本仅用于开发调试已有 Data 卷（需合并 CodeDirectory 哈希到启动 TrustCache）。无需开发者证书或 SystemExtension。
