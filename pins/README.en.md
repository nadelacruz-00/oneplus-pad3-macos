<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
# Pinned inputs

[中文](README.md)

Git inputs are pinned by URL and commit; downloaded files by SHA-256. SDK settings hashes cover only SDKSettings.json, not the entire SDK. Apple inputs stay outside this repository.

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

The builder pinned in kernel-build.lock.toml supplies its own locks for the XNU host toolchain and related build dependencies; metal2vulkan and the Rust nightly toolchain are pinned independently in metal2vulkan.lock.toml.

stock-license-status.lock.toml lists every bundled stock member, including the panel brightness XML, with its redistribution status. Unknown permission is not a license grant.

When changing the Linux kernel pinned in `[linux_boot]` of kernel-build.lock.toml, replace `boot/installer/socinfo.ko` with the module from the same release's kernel package and update `[socinfo]` in installer.lock.toml.
