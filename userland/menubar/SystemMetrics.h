// SPDX-License-Identifier: BSD-2-Clause-Patent
// System metrics reader for ErhaiStatus: lightweight Mach CPU/VM counters,
// 64-bit NET_RT_IFLIST2 live network throughput, sorted CPU cluster frequency
// domains, and AppleSmartBattery power telemetry.
#import <Foundation/Foundation.h>

typedef struct {
    BOOL valid;
    double totalPercent;
    double userPercent;
    double systemPercent;
} ErhaiCpuSample;

typedef struct {
    BOOL valid;
    uint64_t totalBytes;
    uint64_t usedBytes;
    uint64_t compressedBytes;
    double usedPercent;
} ErhaiMemSample;

typedef NS_ENUM(NSInteger, ErhaiNetLinkKind) {
    ErhaiNetLinkNone = 0,
    ErhaiNetLinkWiFi,
    ErhaiNetLinkEthernet,
    ErhaiNetLinkCellular,
};

typedef struct {
    BOOL valid;
    BOOL activeLink;
    ErhaiNetLinkKind primaryKind;
    char primaryInterface[16];
    uint64_t rxBytesPerSec;
    uint64_t txBytesPerSec;
    uint64_t sessionRxBytes;
    uint64_t sessionTxBytes;
} ErhaiNetSample;

typedef struct {
    unsigned cores;
    uint32_t currentKhz;
    uint32_t maxKhz;
    BOOL valid;
} ErhaiClusterInfo;

enum { kErhaiMaxClusters = 4 };

typedef struct {
    unsigned clusterCount;
    ErhaiClusterInfo clusters[kErhaiMaxClusters];
    BOOL cpuModeValid;
    int cpuMode;          // kern.erhai_cpu.mode: 0 boot, 1 fixed, 2 load governor
    BOOL cpuTempValid;
    double cpuTempC;      // PianoThermal hottest-cpu-deci-c / 10.0
    BOOL loadValid;
    double load1m;
    BOOL swapValid;
    uint64_t swapUsedBytes;
    BOOL pressureValid;
    int pressureLevel;    // kern.memorystatus_vm_pressure_level: 1 normal, 2 warn, 4 critical
} ErhaiMenuDetails;

typedef struct {
    BOOL valid;
    BOOL online;          // AppleRawExternalConnected (fallback: ExternalConnected)
    BOOL externalConnected;
    BOOL charging;
    BOOL fullyCharged;
    int percent;
    int voltageMv;
    int amperageMa;
    double temperatureC;
    BOOL temperatureValid;
    unsigned timeToFullMin;
    unsigned timeToEmptyMin;
    uint32_t adapterWatts;
    char adapterDescription[64];
    BOOL telemetryValid;
    uint32_t systemVoltageInMv;
    uint32_t systemCurrentInMa;
    uint64_t systemPowerInMw;
    int64_t batteryPowerMw;
    uint64_t systemLoadMw;
} ErhaiPowerSample;

@interface ErhaiMetricsCollector : NSObject

- (instancetype)init;
- (ErhaiCpuSample)sampleCpu;
- (ErhaiMemSample)sampleMemory;
- (ErhaiNetSample)sampleNetwork;
- (ErhaiMenuDetails)sampleMenuDetails;
- (ErhaiPowerSample)readPowerFull:(BOOL)full;

@end
