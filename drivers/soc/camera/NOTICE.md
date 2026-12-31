<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
# Third-party notices

The following adapted files originate from `https://github.com/lenzhang/UniXNU-xiaomipad8pro`, commit `751a0a12a6169c1af1d1d9f3e2b7ae2a8bd004cb`, `package/PianoCamera`, under BSD-2-Clause-Patent, copyright (c) 2026 Leo Zhang:

- `BitI2c.h`, `CameraHw.h`, `CameraIsp.h`, `CameraPlan.h`, `CameraPower.h`, `CameraSmmu.h`, `CameraSmmuWindow.h`, `CameraStream.h`, `CameraSurvey.h`, `CciMaster.h`, `Sm8750Camera.cpp`, `Sm8750CameraABI.h`, `tests/camera_host.cpp`.
- The build consumes `package/include/`, `package/PianoPower/SpmiObserver.h`, `package/PianoKeyboard/CmdDb.h`, and `tooling/k27/NativeKextGlue.cpp` from the same pinned commit. Their original notices remain in those dependencies. `PianoMmVotes.h` uses the multimedia vote storage provided by PianoA830.

The original BSD license is retained in `LICENSE`. Board configuration, sensor sequencing, SMMU synchronization, DMA validation, idle startup and client shutdown have been adapted.

`SmartSensTables.h` contains register data from `drivers/media/i2c/sc1300cs.c` and `sc820cs.c` in `https://github.com/yzddmr6/linux-sm8750`, commit `658c139dd9f3f51acd019545febb65f7a7956be2`, under GPL-2.0-only. The original sources cite TheMojoMan/oneplus-erhai-linux commit `74ba8ddb4dc8fd930841b6802053b4362b59ce46`, Android bus captures, and copyright Qualcomm Innovation Center, Inc. `SmartSens.h` follows those drivers' control encoding and retains the MediaTek attribution for the vendor reference, commit `9c93b939b3198a82775bbe3fb74f6e647b533825` of `oppo-source/android_kernel_oppo_mt6835` (copyright 2015/2018 MediaTek Inc., GPL-2.0).

`CameraTables.h` retains the 103-entry CSIPHY lane data from the pinned UniXNU `data/camera/csiphy-v2.4.tbl`. Its Linux source is `drivers/media/platform/qcom/camss/camss-csiphy-3ph-1-0.c` in yzddmr6/linux-sm8750 at 7f8d6bedde479a01f4a05d6d0581b43c7fd20a01, as recorded in the top-level `NOTICE`. License: GPL-2.0-only; copyright (c) 2011–2015 The Linux Foundation and (c) 2016–2018 Linaro Ltd. The SmartSens reference Linux revision uses a different CSIPHY source without a `CAMSS_8750` initialization case; it is not claimed as the source of this lane table.

`drivers/board/erhai/camera/CameraShading.h` contains lens shading tables from `com.qti.tuned.erhaimain.bin` and `com.qti.tuned.erhaifront.bin` of OnePlus OTA C.34, as recorded in the top-level `pins/stock-license-status.lock.toml`, under `LicenseRef-OnePlus-C34-Stock`.

New adapter and client files have their licenses declared individually. No Apple SDK, kernel collection or system-volume material is included.
