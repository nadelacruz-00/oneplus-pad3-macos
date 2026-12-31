# Sm8750Wifi

The Qualcomm WCN7860 Wi-Fi of the SM8750 (PCI 17cb:110e on PCIe0) for macOS. `Sm8750Wifi.kext` owns the chip: its power, the PCIe
link, the firmware, the station and the data path, all on one thread. `Sm8750WifiEthernet.kext` is what macOS sees of it: the
built-in `en0` and the requests of the system's Wi-Fi service. `../Sm8750AirLink` is the AWDL side.

`en0` exists from the boot on. The radio starts once the board's firmware has been handed to the driver and `sm8750-wifi` is not 0;
the kernel arguments are listed at the top of `Sm8750Wifi.cpp`. A pass goes through levels 2 to 8 and stops at the first that
fails, with WLAN_EN low and PERST# asserted; the driver then starts again from level 2 after a back-off, and at every wake from a
system sleep.

| Level | What | Files |
|---|---|---|
| 2 | the PMU's rails (shared with Bluetooth) and WLAN_EN | `WifiSurvey.h` (cmd-db and the PMIC's regulators), `WifiBringup.h` |
| 3 | PCIe0, its PHY, the endpoint and its SMMU stream | `WifiBringup.h`, `WifiPhySeq.h` |
| 4 | the firmware over MHI: BHI, BHIe, mission mode | `WifiMhi.h`, `WifiPbl.h`, `WifiIrq.h`, `WifiSmmuWindow.h`, `../WifiFirmware.cpp`, `WifiSha256.h`, `WifiRddm.h` (its crash dump) |
| 5 | the firmware's QMI service over the IPC router | `WifiChannels.h`, `WifiQrtr.c`, `WifiQmi.h`, `WifiWlfw.h` |
| 6 | the copy engine, the host transport, the firmware's messages, two passive scans | `WifiCe.h`, `WifiHtc.h`, `WifiWmi.h`, `WifiHtt.h`, `WifiLink.h` |
| 7 | the joins and the scans the system asks for | `WifiSta.h`, `WifiAssoc.h`, `WifiDot11.h`, `WifiHtVht.h`, `WifiHe.h`, `WifiSae.h`, `WifiBip.h`, `WifiBa.h`, `WifiNameScan.h` |
| 8 | the data path, the keys and the 802.1X port | `WifiDp.h`, `WifiNet.h`, `Sm8750WifiNet.h` |

`WifiHw.h` has the register and wire facts, each with its source. `WifiAwdlBridge.h` and `WifiAwdlFrame.h` are the radio's half of
AWDL. `Sm8750Wifi80211.h`, `Sm8750Wifi80211Uc.h` and `WifiApple80211.h` answer the system's 802.11 requests. Every `Wifi*.h` is
portable: `tests/` and `../tests/` run them on the host against models of the chip, the firmware and an access point.

Sources and licences: `UPSTREAM`, `LICENSE`.
