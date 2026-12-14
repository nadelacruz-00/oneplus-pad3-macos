<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
# 固定输入

[English](README.en.md)

Git 输入以 URL 和提交固定，下载文件以 SHA-256 固定。SDK settings 哈希只覆盖 SDKSettings.json，不代表整个 SDK。Apple 输入留在仓外。

- [apple.lock.toml](apple.lock.toml)
- [audio.lock.toml](audio.lock.toml)
- [firmware.lock.toml](firmware.lock.toml)
- [image-tools.lock.toml](image-tools.lock.toml)
- [installer.lock.toml](installer.lock.toml)
- [kernel-build.lock.toml](kernel-build.lock.toml)
- [kernel.lock.toml](kernel.lock.toml)
- [keyboard.lock.toml](keyboard.lock.toml)
- [metal2vulkan.lock.toml](metal2vulkan.lock.toml)
- [perf-benchmarks.lock.toml](perf-benchmarks.lock.toml)
- [sensors.lock.toml](sensors.lock.toml)
- [stock-license-status.lock.toml](stock-license-status.lock.toml)
- [vendor-firmware.lock.toml](vendor-firmware.lock.toml)

kernel-build.lock.toml 固定的 builder 通过自身锁文件固定 XNU 宿主机工具链与相关构建依赖；metal2vulkan 与 Rust nightly 版本独立固定在 metal2vulkan.lock.toml。

stock-license-status.lock.toml 逐个列出随仓的原厂成员（包括屏幕亮度配置）及其再分发状态。许可未知不等于获得授权。

换 kernel-build.lock.toml 中 `[linux_boot]` 固定的 Linux 内核时，把 `boot/installer/socinfo.ko` 换成同一版本内核包里的模块，并更新 installer.lock.toml 的 `[socinfo]`。
