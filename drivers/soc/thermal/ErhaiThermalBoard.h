// SPDX-License-Identifier: BSD-2-Clause-Patent
// Origin: lenzhang/UniXNU-xiaomipad8pro@2438556c77c90c22c7b76e57eb8b40c44b35f1af
// Board parameters from sm8750-erhai.dts, pmk8550.dtsi and sm8750.dtsi,
// linux-sm8750 658c139dd9f3f51acd019545febb65f7a7956be2.
#pragma once
#include <stdint.h>
namespace erhai {
// Sensors 1..passiveLast carry the controller's passive zones.
struct Controller { uint32_t tm; unsigned count, passiveLast; };
constexpr Controller tsens[] = {{0xc228000,15,12},{0xc229000,7,4},{0xc22a000,16,8},{0xc22b000,9,0}};
// Trips in millidegrees, linux-sm8750 e87020348141 (erhai-v1.0.2):
//  every TSENS zone: hot 120/5 C, critical 125 C (sm8750.dtsi 7480-7497 and on); Linux's hot trip has no action here.
//  CPU, TSENS0 s1-12 (CPUs 0-5) and TSENS1 s1-4 (CPUs 6-7): passive 118/8 C, poll 250 ms (sm8750-erhai.dts 381-747).
//  GPU, TSENS2 s1-8: passive 105/5 C (sm8750.dtsi gpuss0-7, 7876 on); unpolled there, every 4 ms in the stock
//  vendor_boot DTB (gpuss-0..7), so evaluated at each TSENS read.
//  XO: passive 88/8 C on both clusters and the GPU from state 5, 90/10 C on both clusters, hot 100 C, poll 5 s
//  (sm8750-erhai.dts 768-822, the stock sys-therm-0 zone).
struct Trip { int milliC, hystMilliC; };
constexpr Trip tsensHot{120000, 5000}, cpuPassive{118000, 8000}, gpuPassive{105000, 5000};
constexpr Trip xoPassive0{88000, 8000}, xoPassive1{90000, 10000}, xoHot{100000, 0};
constexpr int criticalMilliC = 125000;
// polling-delay-passive: sm8750-erhai.dts cpu-*-*-thermal and xo-thermal, stock vendor_boot DTB gpuss-0..7.
constexpr unsigned cpuPollMs = 250, gpuPollMs = 4, xoPollMs = 5000;
constexpr unsigned xoGpuLowerState = 5;
}
namespace sm8750thermal::scmi {
constexpr uint64_t kShmemTx=0x17b4e000, kMboxTx=0x17830000;
constexpr uint32_t kDoorbell=0x104, kShmemBytes=0x200;
}
namespace sm8750thermal::adc {
constexpr uint64_t kSpmiCore=0xc400000, kSpmiCnfg=0xc42d000, kSpmiObsv=0xc440000, kSpmiChnls=0xc500000;
constexpr uint32_t kCoreBytes=0x3000, kCnfgBytes=0x1000, kObsvBytes=0x8000, kChnlBytes=0x1000;
enum class Gen : uint8_t { gen3, gen4 };
// What a channel is for. The first four are the charging-safety ones (package/include/Sm8750BoardTemps.h).
enum class Role : uint8_t { battery, charger, connector, connector2, board };

constexpr uint32_t kPullUpOhms = 100000;
constexpr uint32_t kFullScaleGen3 = 1u << 14, kFullScaleGen4 = 0xffff;
constexpr uint16_t kInvalidCodeGen3 = 0x8000;   // Gen3's "no data" marker (a valid mid-scale ratio on Gen4)

struct ChannelDesc {
  const char *name;        // short name: the console and the IORegistry
  const char *label;       // DT label
  const char *zone;        // DT thermal zone (minus "-thermal")
  uint16_t reg;            // DT reg: bus << 13 | SID << 8 | ADC channel
  Gen gen;
  uint16_t decimation;     // DT qcom,decimation
  uint16_t settleUs;       // DT qcom,hw-settle-time
  Role role;
  constexpr uint8_t bus() const { return uint8_t((reg >> 13) & 3); }
  constexpr uint8_t sid() const { return uint8_t((reg >> 8) & 0x1f); }
  constexpr uint8_t channel() const { return uint8_t(reg & 0xff); }
  constexpr uint32_t fullScale() const { return gen == Gen::gen4 ? kFullScaleGen4 : kFullScaleGen3; }
};

constexpr ChannelDesc xo={"xo","xo-therm","xo",0x44,Gen::gen3,1360,200,Role::board};
// sm8750-erhai.dts pmk8550_vadc channel@144: PM8550 (SID 1) skin NTC, set up as xo-therm. Telemetry only: the stock
// zone on it (sys-therm-2, 60 C) skips GPU snapshots and cools nothing.
constexpr ChannelDesc skin={"skin","skin-therm","skin",0x144,Gen::gen3,1360,200,Role::board};
constexpr uint16_t kDecimations[3] = {85, 340, 1360};
constexpr uint32_t kSettleUs[16] = {15, 100, 200, 300, 400, 500, 600, 700, 1000, 2000, 4000, 8000, 16000, 32000, 64000, 128000};

constexpr int decimationIndex(uint16_t d)
{
  for (int i = 0; i < 3; ++i)
    if (kDecimations[i] == d) return i;
  return -1;
}
constexpr int settleIndex(uint32_t us)
{
  for (int i = 0; i < 16; ++i)
    if (kSettleUs[i] == us) return i;
  return -1;
}
}
