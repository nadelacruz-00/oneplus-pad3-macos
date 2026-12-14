// SPDX-License-Identifier: BSD-2-Clause-Patent
// System metrics collector for ErhaiStatus.
// Closed-popover sampling uses Mach host counters, 64-bit NET_RT_IFLIST2 byte
// counters, and lightweight IORegistry power telemetry. Detailed CPU clusters,
// thermal/speed limits, swap, pressure, IPv4 addresses, GPU/display/backlight,
// UFS storage, and uptime are sampled only while the popover is open.
#import "SystemMetrics.h"
#import "StatusFormat.h"
#include <CoreGraphics/CoreGraphics.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/pwr_mgt/IOPM.h>
#include <arpa/inet.h>
#include <errno.h>
#include <ifaddrs.h>
#include <mach/mach.h>
#include <mach/mach_host.h>
#include <net/if.h>
#include <net/if_dl.h>
#include <net/route.h>
#include <netinet/in.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/socket.h>
#include <sys/sysctl.h>
#include <sys/time.h>
#include <time.h>

enum { kErhaiMaxTrackedIfs = 24 };

typedef struct {
    uint16_t index;
    char name[16];
    uint64_t ibytes;
    uint64_t obytes;
} ErhaiIfCounter;

static BOOL readSysctlU64(const char *name, uint64_t *out) {
    size_t sz = sizeof(*out);
    return sysctlbyname(name, out, &sz, NULL, 0) == 0 && sz == sizeof(*out);
}

static BOOL readSysctlInt(const char *name, int *out) {
    size_t sz = sizeof(*out);
    return sysctlbyname(name, out, &sz, NULL, 0) == 0 && sz == sizeof(*out);
}

static BOOL readSysctlStr(const char *name, char *buf, size_t cap) {
    if (!buf || cap == 0) return NO;
    size_t sz = cap;
    if (sysctlbyname(name, buf, &sz, NULL, 0) != 0) return NO;
    buf[cap - 1] = '\0';
    return buf[0] != '\0';
}

static BOOL cfReadInt64(CFDictionaryRef dict, CFStringRef key, int64_t *out) {
    if (!dict) return NO;
    CFTypeRef v = CFDictionaryGetValue(dict, key);
    if (!v || CFGetTypeID(v) != CFNumberGetTypeID()) return NO;
    return CFNumberGetValue((CFNumberRef)v, kCFNumberSInt64Type, out) ? YES : NO;
}

static BOOL cfReadBool(CFTypeRef v, BOOL *out) {
    if (!v) return NO;
    if (CFGetTypeID(v) == CFBooleanGetTypeID()) {
        *out = CFBooleanGetValue((CFBooleanRef)v) ? YES : NO;
        return YES;
    }
    if (CFGetTypeID(v) == CFNumberGetTypeID()) {
        int64_t n = 0;
        if (CFNumberGetValue((CFNumberRef)v, kCFNumberSInt64Type, &n)) {
            *out = n != 0;
            return YES;
        }
    }
    return NO;
}

static BOOL regReadInt64(io_service_t svc, CFStringRef key, int64_t *out) {
    CFTypeRef v = IORegistryEntryCreateCFProperty(svc, key, kCFAllocatorDefault, 0);
    if (!v) return NO;
    BOOL ok = NO;
    if (CFGetTypeID(v) == CFNumberGetTypeID()) {
        ok = CFNumberGetValue((CFNumberRef)v, kCFNumberSInt64Type, out) ? YES : NO;
    }
    CFRelease(v);
    return ok;
}

static BOOL regReadBool(io_service_t svc, CFStringRef key, BOOL *out) {
    CFTypeRef v = IORegistryEntryCreateCFProperty(svc, key, kCFAllocatorDefault, 0);
    if (!v) return NO;
    BOOL ok = cfReadBool(v, out);
    CFRelease(v);
    return ok;
}

static int64_t signExtend32IfNeeded(int64_t v) {
    // 32-bit OSNumber signed values may arrive zero-extended in [2^31, 2^32 - 1].
    if (v > (int64_t)INT32_MAX && v <= (int64_t)UINT32_MAX) {
        return (int64_t)(int32_t)(uint32_t)v;
    }
    return v;
}

static uint32_t clusterSortKey(const ErhaiClusterInfo *c) {
    return c->maxKhz > 0 ? c->maxKhz : c->currentKhz;
}

@implementation ErhaiMetricsCollector {
    host_t _host;
    vm_size_t _pageSize;
    uint64_t _totalMemBytes;

    BOOL _havePrevCpu;
    uint64_t _prevUser;
    uint64_t _prevNice;
    uint64_t _prevSys;
    uint64_t _prevIdle;
    ErhaiCpuSample _lastCpuSample;

    uint8_t *_netBuf;
    size_t _netBufCap;
    BOOL _haveNetSample;
    uint64_t _prevNetNs;
    uint64_t _cumulativeRx;
    uint64_t _cumulativeTx;
    unsigned _prevIfCount;
    ErhaiIfCounter _prevIfs[kErhaiMaxTrackedIfs];
    ErhaiNetSample _lastNetSample;
    char _wifiBsdName[16];

    unsigned _perfLevelCount;
    unsigned _perfLevelCores[kErhaiMaxClusters];
    unsigned _totalPhysicalCores;

    // Looked up lazily: services may finish matching after LaunchAgent startup.
    io_service_t _battery;
    io_service_t _thermal;
    io_service_t _dpu;
    io_service_t _backlight;
}

- (instancetype)init {
    self = [super init];
    if (!self) return nil;
    _host = mach_host_self();
    _pageSize = 4096;
    (void)host_page_size(_host, &_pageSize);
    (void)readSysctlU64("hw.memsize", &_totalMemBytes);
    _battery = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("AppleSmartBattery"));
    _thermal = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("Sm8750Thermal"));
    _dpu = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("Sm8750Dpu"));
    _backlight = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("ErhaiBacklight"));
    [self resolveWifiInterfaceName];

    int total = 0;
    if (readSysctlInt("hw.physicalcpu", &total) && total > 0) {
        _totalPhysicalCores = (unsigned)total;
    }
    int levels = 0;
    if (readSysctlInt("hw.nperflevels", &levels) && levels > 0) {
        if (levels > kErhaiMaxClusters) levels = kErhaiMaxClusters;
        for (int i = 0; i < levels; ++i) {
            char key[64];
            snprintf(key, sizeof(key), "hw.perflevel%d.physicalcpu", i);
            int cores = 0;
            if (readSysctlInt(key, &cores) && cores > 0) {
                _perfLevelCores[_perfLevelCount++] = (unsigned)cores;
            }
        }
    }
    return self;
}

- (void)dealloc {
    if (_battery) IOObjectRelease(_battery);
    if (_thermal) IOObjectRelease(_thermal);
    if (_dpu) IOObjectRelease(_dpu);
    if (_backlight) IOObjectRelease(_backlight);
    if (_host) mach_port_deallocate(mach_task_self(), _host);
    free(_netBuf);
}

- (void)resolveWifiInterfaceName {
    if (_wifiBsdName[0] != '\0') return;
    static const char *const kWifiServices[2] = { "Sm8750WifiEthernet", "Sm8750Wifi80211" };
    for (size_t i = 0; i < 2 && _wifiBsdName[0] == '\0'; ++i) {
        io_service_t svc = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching(kWifiServices[i]));
        if (!svc) continue;
        CFTypeRef nameRef = IORegistryEntrySearchCFProperty(svc, kIOServicePlane, CFSTR("BSD Name"),
                                                            kCFAllocatorDefault, kIORegistryIterateRecursively);
        IOObjectRelease(svc);
        if (nameRef) {
            if (CFGetTypeID(nameRef) == CFStringGetTypeID()) {
                CFStringGetCString((CFStringRef)nameRef, _wifiBsdName, sizeof(_wifiBsdName), kCFStringEncodingUTF8);
            }
            CFRelease(nameRef);
        }
    }
}

- (ErhaiNetLinkKind)classifyInterfaceName:(const char *)name {
    if (!name || name[0] == '\0') return ErhaiNetLinkNone;
    if (_wifiBsdName[0] != '\0') {
        if (strcmp(name, _wifiBsdName) == 0) return ErhaiNetLinkWiFi;
    } else if (strcmp(name, "en0") == 0 || strcmp(name, "en1") == 0) {
        return ErhaiNetLinkWiFi;
    }
    if (strncmp(name, "pdp_ip", 6) == 0) return ErhaiNetLinkCellular;
    return ErhaiNetLinkEthernet;
}

- (ErhaiCpuSample)sampleCpu {
    ErhaiCpuSample out = {0};
    natural_t cpuCount = 0;
    processor_info_array_t cpuInfo = NULL;
    mach_msg_type_number_t numCpuInfo = 0;
    kern_return_t kr = host_processor_info(_host, PROCESSOR_CPU_LOAD_INFO, &cpuCount, &cpuInfo, &numCpuInfo);
    if (kr != KERN_SUCCESS || !cpuInfo || cpuCount == 0) return out;

    uint64_t user = 0, nice = 0, sys = 0, idle = 0;
    for (natural_t i = 0; i < cpuCount; ++i) {
        const integer_t *ticks = &cpuInfo[(size_t)i * CPU_STATE_MAX];
        user += (uint32_t)ticks[CPU_STATE_USER];
        nice += (uint32_t)ticks[CPU_STATE_NICE];
        sys  += (uint32_t)ticks[CPU_STATE_SYSTEM];
        idle += (uint32_t)ticks[CPU_STATE_IDLE];
    }
    vm_deallocate(mach_task_self(), (vm_address_t)cpuInfo, (vm_size_t)numCpuInfo * sizeof(integer_t));

    if (_havePrevCpu) {
        uint64_t dUser = (user - _prevUser) + (nice - _prevNice);
        uint64_t dSys  = sys - _prevSys;
        uint64_t dIdle = idle - _prevIdle;
        uint64_t dTot  = dUser + dSys + dIdle;
        if (dTot == 0) {
            return _lastCpuSample;
        }
        out.userPercent   = 100.0 * (double)dUser / (double)dTot;
        out.systemPercent = 100.0 * (double)dSys / (double)dTot;
        out.totalPercent  = 100.0 * (double)(dUser + dSys) / (double)dTot;
        out.valid = YES;
        _lastCpuSample = out;
    }
    _prevUser = user;
    _prevNice = nice;
    _prevSys  = sys;
    _prevIdle = idle;
    _havePrevCpu = YES;
    return out;
}

- (ErhaiMemSample)sampleMemory {
    ErhaiMemSample out = {0};
    out.totalBytes = _totalMemBytes;
    vm_statistics64_data_t vm = {0};
    mach_msg_type_number_t count = HOST_VM_INFO64_COUNT;
    kern_return_t kr = host_statistics64(_host, HOST_VM_INFO64, (host_info64_t)&vm, &count);
    if (kr != KERN_SUCCESS) return out;

    uint64_t appPages = vm.internal_page_count > vm.purgeable_count
        ? (vm.internal_page_count - vm.purgeable_count) : 0;
    uint64_t wiredPages = vm.wire_count;
    uint64_t compPages = vm.compressor_page_count;

    out.appBytes = appPages * (uint64_t)_pageSize;
    out.wiredBytes = wiredPages * (uint64_t)_pageSize;
    out.compressedBytes = compPages * (uint64_t)_pageSize;
    out.usedBytes = (appPages + wiredPages + compPages) * (uint64_t)_pageSize;
    out.availableBytes = out.totalBytes > out.usedBytes ? (out.totalBytes - out.usedBytes) : 0;
    if (out.totalBytes > 0) {
        double pct = 100.0 * (double)out.usedBytes / (double)out.totalBytes;
        out.usedPercent = erhai_clamp_percent(pct);
    }
    out.valid = YES;
    return out;
}

- (ErhaiNetSample)sampleNetwork {
    uint64_t nowNs = clock_gettime_nsec_np(CLOCK_MONOTONIC_RAW);
    if (_haveNetSample && nowNs >= _prevNetNs && (nowNs - _prevNetNs) < 50000000ULL) {
        return _lastNetSample;
    }

    ErhaiNetSample out = {0};
    [self resolveWifiInterfaceName];

    int mib[6] = { CTL_NET, PF_ROUTE, 0, 0, NET_RT_IFLIST2, 0 };
    size_t len = 0;
    BOOL sysctlOk = NO;
    for (unsigned attempt = 0; attempt < 3; ++attempt) {
        size_t needed = 0;
        if (sysctl(mib, 6, NULL, &needed, NULL, 0) != 0 || needed == 0) {
            return _haveNetSample ? _lastNetSample : out;
        }
        size_t targetCap = needed + (needed >> 2) + 2048;
        if (attempt > 0 && _netBufCap * 2 > targetCap) {
            targetCap = _netBufCap * 2;
        }
        if (targetCap > _netBufCap) {
            uint8_t *nb = (uint8_t *)realloc(_netBuf, targetCap);
            if (!nb) return _haveNetSample ? _lastNetSample : out;
            _netBuf = nb;
            _netBufCap = targetCap;
        }
        len = _netBufCap;
        if (sysctl(mib, 6, _netBuf, &len, NULL, 0) == 0 && len > 0) {
            sysctlOk = YES;
            break;
        }
        if (errno != ENOMEM) {
            return _haveNetSample ? _lastNetSample : out;
        }
    }
    if (!sysctlOk) {
        return _haveNetSample ? _lastNetSample : out;
    }

    ErhaiIfCounter curIfs[kErhaiMaxTrackedIfs];
    unsigned curIfCount = 0;
    uint64_t tickDeltaRx = 0;
    uint64_t tickDeltaTx = 0;
    uint64_t totalRxPkts = 0;
    uint64_t totalTxPkts = 0;
    uint64_t totalErrs = 0;

    int bestRank = 0;
    uint64_t bestTraffic = 0;
    ErhaiNetLinkKind bestKind = ErhaiNetLinkNone;
    char bestName[16] = {0};

    size_t off = 0;
    const size_t minDlOffset = sizeof(struct if_msghdr2) + offsetof(struct sockaddr_dl, sdl_data);
    ErhaiRtMsgView view;
    while (erhai_rtmsg_next(_netBuf, len, &off, &view)) {
        if (view.type == RTM_IFINFO2 && view.msglen >= minDlOffset) {
            struct if_msghdr2 ifm2;
            memcpy(&ifm2, view.payload, sizeof(ifm2));
            const int reqFlags = IFF_UP | IFF_RUNNING;
            if ((ifm2.ifm_flags & reqFlags) == reqFlags && !(ifm2.ifm_flags & IFF_LOOPBACK)) {
                char ifname[16];
                if (erhai_extract_rt_ifname(view.payload, view.msglen,
                                            sizeof(struct if_msghdr2),
                                            offsetof(struct sockaddr_dl, sdl_family),
                                            offsetof(struct sockaddr_dl, sdl_nlen),
                                            offsetof(struct sockaddr_dl, sdl_data),
                                            AF_LINK, ifname, sizeof(ifname)) &&
                    erhai_is_counted_net_interface(ifname)) {
                    uint64_t ib = ifm2.ifm_data.ifi_ibytes;
                    uint64_t ob = ifm2.ifm_data.ifi_obytes;
                    totalRxPkts += ifm2.ifm_data.ifi_ipackets;
                    totalTxPkts += ifm2.ifm_data.ifi_opackets;
                    totalErrs += ifm2.ifm_data.ifi_ierrors + ifm2.ifm_data.ifi_oerrors;
                    uint64_t ifDelta = 0;

                    if (_haveNetSample) {
                        for (unsigned p = 0; p < _prevIfCount; ++p) {
                            if (_prevIfs[p].index == ifm2.ifm_index &&
                                strcmp(_prevIfs[p].name, ifname) == 0) {
                                uint64_t dRx = ib >= _prevIfs[p].ibytes ? (ib - _prevIfs[p].ibytes) : 0;
                                uint64_t dTx = ob >= _prevIfs[p].obytes ? (ob - _prevIfs[p].obytes) : 0;
                                tickDeltaRx += dRx;
                                tickDeltaTx += dTx;
                                ifDelta = dRx + dTx;
                                break;
                            }
                        }
                    }

                    if (curIfCount < kErhaiMaxTrackedIfs) {
                        ErhaiIfCounter *slot = &curIfs[curIfCount++];
                        slot->index = ifm2.ifm_index;
                        memcpy(slot->name, ifname, sizeof(slot->name));
                        slot->ibytes = ib;
                        slot->obytes = ob;
                    }

                    ErhaiNetLinkKind kind = [self classifyInterfaceName:ifname];
                    // Prefer an interface carrying live packets or real received frames over an empty stub en0.
                    int rank = (ifDelta > 0) ? 4 : ((ib > 0) ? (kind == ErhaiNetLinkWiFi ? 3 : 2) : 1);
                    if (rank > bestRank || (rank == bestRank && ifDelta > bestTraffic)) {
                        bestRank = rank;
                        bestTraffic = ifDelta;
                        bestKind = kind;
                        memcpy(bestName, ifname, sizeof(bestName));
                    }
                }
            }
        }
    }

    uint64_t prevCumRx = _cumulativeRx;
    uint64_t prevCumTx = _cumulativeTx;
    _cumulativeRx += tickDeltaRx;
    _cumulativeTx += tickDeltaTx;

    double dtSec = (_haveNetSample && nowNs > _prevNetNs) ? (double)(nowNs - _prevNetNs) / 1e9 : 0.0;
    out.valid = YES;
    out.activeLink = curIfCount > 0;
    out.primaryKind = out.activeLink ? bestKind : ErhaiNetLinkNone;
    memcpy(out.primaryInterface, bestName, sizeof(out.primaryInterface));
    if (_haveNetSample && dtSec <= 15.0) {
        out.rxBytesPerSec = erhai_compute_net_rate(prevCumRx, _cumulativeRx, dtSec);
        out.txBytesPerSec = erhai_compute_net_rate(prevCumTx, _cumulativeTx, dtSec);
    } else {
        out.rxBytesPerSec = 0;
        out.txBytesPerSec = 0;
    }
    out.sessionRxBytes = _cumulativeRx;
    out.sessionTxBytes = _cumulativeTx;
    out.totalRxPackets = totalRxPkts;
    out.totalTxPackets = totalTxPkts;
    out.totalErrors = totalErrs;

    _prevIfCount = curIfCount;
    if (curIfCount > 0) {
        memcpy(_prevIfs, curIfs, (size_t)curIfCount * sizeof(ErhaiIfCounter));
    }
    _prevNetNs = nowNs;
    _haveNetSample = YES;
    _lastNetSample = out;
    return out;
}

- (void)sampleIPv4AddressesInto:(ErhaiMenuDetails *)out primaryInterface:(const char *)primaryIf {
    struct ifaddrs *ifap = NULL;
    if (getifaddrs(&ifap) != 0 || !ifap) return;

    size_t listUsed = 0;
    BOOL primaryRoutable = NO;
    for (struct ifaddrs *ifa = ifap; ifa != NULL; ifa = ifa->ifa_next) {
        if (!ifa->ifa_name || !ifa->ifa_addr) continue;
        if (ifa->ifa_addr->sa_family != AF_INET) continue;
        if ((ifa->ifa_flags & (IFF_UP | IFF_RUNNING)) != (IFF_UP | IFF_RUNNING)) continue;
        if (ifa->ifa_flags & IFF_LOOPBACK) continue;
        if (!erhai_is_counted_net_interface(ifa->ifa_name)) continue;

        char ipBuf[INET_ADDRSTRLEN] = {0};
        const struct sockaddr_in *sin = (const struct sockaddr_in *)ifa->ifa_addr;
        if (!inet_ntop(AF_INET, &sin->sin_addr, ipBuf, sizeof(ipBuf))) continue;
        BOOL routable = (strncmp(ipBuf, "169.254.", 8) != 0);

        BOOL isPrimaryIf = (primaryIf && primaryIf[0] != '\0' && strcmp(ifa->ifa_name, primaryIf) == 0);
        if (isPrimaryIf) {
            if (out->primaryIpv4[0] == '\0' || (!primaryRoutable && routable)) {
                snprintf(out->primaryIpv4, sizeof(out->primaryIpv4), "%s", ipBuf);
                primaryRoutable = routable;
            }
        }

        if (listUsed < sizeof(out->activeIfList) - 4) {
            int wrote = snprintf(out->activeIfList + listUsed,
                                 sizeof(out->activeIfList) - listUsed,
                                 "%s%s:%s", listUsed ? " · " : "", ifa->ifa_name, ipBuf);
            if (wrote > 0) {
                size_t adv = (size_t)wrote;
                listUsed += (adv < sizeof(out->activeIfList) - listUsed) ? adv : (sizeof(out->activeIfList) - 1 - listUsed);
            }
        }
    }
    freeifaddrs(ifap);
}

- (ErhaiMenuDetails)sampleMenuDetailsForPrimaryInterface:(const char *)primaryIf {
    ErhaiMenuDetails out = {0};

    if (!_thermal) {
        _thermal = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("Sm8750Thermal"));
    }
    io_service_t thermal = _thermal;
    if (thermal) {
        for (unsigned d = 0; d < kErhaiMaxClusters; ++d) {
            char curKey[32], maxKey[32], ceilKey[32], hotKey[32];
            snprintf(curKey, sizeof(curKey), "cpu%u-current-khz", d);
            snprintf(maxKey, sizeof(maxKey), "cpu%u-max-khz", d);
            snprintf(ceilKey, sizeof(ceilKey), "cpu%u-ceiling-khz", d);
            snprintf(hotKey, sizeof(hotKey), "cpu%u-hottest-deci-c", d);
            CFStringRef cfCur = CFStringCreateWithCString(kCFAllocatorDefault, curKey, kCFStringEncodingUTF8);
            CFStringRef cfMax = CFStringCreateWithCString(kCFAllocatorDefault, maxKey, kCFStringEncodingUTF8);
            CFStringRef cfCeil = CFStringCreateWithCString(kCFAllocatorDefault, ceilKey, kCFStringEncodingUTF8);
            CFStringRef cfHot = CFStringCreateWithCString(kCFAllocatorDefault, hotKey, kCFStringEncodingUTF8);
            int64_t cur = 0, mx = 0, cl = 0, hot = 0;
            BOOL hasCur = cfCur && regReadInt64(thermal, cfCur, &cur);
            BOOL hasMax = cfMax && regReadInt64(thermal, cfMax, &mx);
            BOOL hasCeil = cfCeil && regReadInt64(thermal, cfCeil, &cl);
            BOOL hasHot = cfHot && regReadInt64(thermal, cfHot, &hot);
            if (cfCur) CFRelease(cfCur);
            if (cfMax) CFRelease(cfMax);
            if (cfCeil) CFRelease(cfCeil);
            if (cfHot) CFRelease(cfHot);
            if (hasCur || hasMax) {
                ErhaiClusterInfo *c = &out.clusters[out.clusterCount++];
                c->currentKhz = hasCur && cur > 0 ? (uint32_t)cur : 0;
                c->maxKhz = hasMax && mx > 0 ? (uint32_t)mx : 0;
                c->ceilingKhz = hasCeil && cl > 0 ? (uint32_t)cl : c->maxKhz;
                if (hasHot) {
                    int64_t deciC = signExtend32IfNeeded(hot);
                    if (deciC > -200 && deciC < 1500) {
                        c->tempValid = YES;
                        c->tempC = (double)deciC / 10.0;
                    }
                }
                c->valid = hasCur && cur > 0;
            }
        }

        int64_t rawDeciC = 0;
        if (regReadInt64(thermal, CFSTR("hottest-cpu-deci-c"), &rawDeciC)) {
            int64_t deciC = signExtend32IfNeeded(rawDeciC);
            if (deciC > -200 && deciC < 1500) {
                out.cpuTempValid = YES;
                out.cpuTempC = (double)deciC / 10.0;
            }
        }

        int64_t limitPct = 0;
        if (regReadInt64(thermal, CFSTR("cpu-speed-limit"), &limitPct) && limitPct >= 0 && limitPct <= 100) {
            out.speedLimitValid = YES;
            out.cpuSpeedLimitPct = (uint32_t)limitPct;
        }
    }

    // Sort domains descending by maxKhz (fallback currentKhz) so Prime comes first (e.g. 3.51 / 1.56 GHz).
    if (out.clusterCount > 1) {
        for (unsigned i = 0; i < out.clusterCount; ++i) {
            for (unsigned j = i + 1; j < out.clusterCount; ++j) {
                uint32_t ki = clusterSortKey(&out.clusters[i]);
                uint32_t kj = clusterSortKey(&out.clusters[j]);
                if (kj > ki || (kj == ki && out.clusters[j].currentKhz > out.clusters[i].currentKhz)) {
                    ErhaiClusterInfo tmp = out.clusters[i];
                    out.clusters[i] = out.clusters[j];
                    out.clusters[j] = tmp;
                }
            }
        }
    }
    if (out.clusterCount > 0) {
        if (_perfLevelCount == out.clusterCount) {
            for (unsigned p = 0; p < _perfLevelCount; ++p) {
                out.clusters[p].cores = _perfLevelCores[p];
            }
        } else if (out.clusterCount == 1 && _totalPhysicalCores > 0) {
            out.clusters[0].cores = _totalPhysicalCores;
        }
    }

    int mode = 0;
    if (readSysctlInt("kern.erhai_cpu.mode", &mode)) {
        out.cpuModeValid = YES;
        out.cpuMode = mode;
    }

    double loads[3] = {0};
    if (getloadavg(loads, 3) >= 3) {
        out.loadValid = YES;
        out.load1m = loads[0];
        out.load5m = loads[1];
        out.load15m = loads[2];
    }

    struct xsw_usage xsw = {0};
    size_t xswSize = sizeof(xsw);
    if (sysctlbyname("vm.swapusage", &xsw, &xswSize, NULL, 0) == 0 && xswSize >= sizeof(xsw)) {
        out.swapValid = YES;
        out.swapUsedBytes = xsw.xsu_used;
        out.swapTotalBytes = xsw.xsu_total;
    }

    int pressure = 0;
    if (readSysctlInt("kern.memorystatus_vm_pressure_level", &pressure)) {
        out.pressureValid = YES;
        out.pressureLevel = pressure;
    }

    [self sampleIPv4AddressesInto:&out primaryInterface:primaryIf];

    int gpuAvail = 0, gpuUser = 0, gpuIrq = 0;
    if (readSysctlInt("machdep.sm8750_gpu_max_available_mhz", &gpuAvail) && gpuAvail > 0) {
        out.gpuValid = YES;
        out.gpuMaxMhz = (uint32_t)gpuAvail;
        if (readSysctlInt("machdep.sm8750_gpu_max_mhz", &gpuUser) && gpuUser > 0) {
            out.gpuCeilingMhz = (uint32_t)gpuUser;
        } else {
            out.gpuCeilingMhz = out.gpuMaxMhz;
        }
        if (readSysctlInt("machdep.sm8750_gpu_irq_active", &gpuIrq)) {
            out.gpuIrqActive = (gpuIrq != 0);
        }
    }

    CGDisplayModeRef dmode = CGDisplayCopyDisplayMode(CGMainDisplayID());
    if (dmode) {
        size_t pw = CGDisplayModeGetPixelWidth(dmode);
        size_t ph = CGDisplayModeGetPixelHeight(dmode);
        double hz = CGDisplayModeGetRefreshRate(dmode);
        if (pw > 0 && ph > 0) {
            out.displayValid = YES;
            out.displayWidthPx = (uint32_t)pw;
            out.displayHeightPx = (uint32_t)ph;
            out.displayRefreshHz = hz > 1.0 ? (uint32_t)llround(hz) : 0;
        }
        CGDisplayModeRelease(dmode);
    }
    if (!_dpu) {
        _dpu = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("Sm8750Dpu"));
    }
    if (_dpu) {
        int64_t dpuHz = 0;
        if (regReadInt64(_dpu, CFSTR("sm8750-dpu-refresh-hz"), &dpuHz) && dpuHz > 0) {
            out.displayValid = YES;
            out.displayRefreshHz = (uint32_t)dpuHz;
        }
    }

    if (!_backlight) {
        _backlight = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("ErhaiBacklight"));
    }
    if (_backlight) {
        CFTypeRef dpRef = IORegistryEntryCreateCFProperty(_backlight, CFSTR("IODisplayParameters"),
                                                          kCFAllocatorDefault, 0);
        if (dpRef && CFGetTypeID(dpRef) == CFDictionaryGetTypeID()) {
            CFTypeRef bRef = CFDictionaryGetValue((CFDictionaryRef)dpRef, CFSTR("brightness"));
            if (bRef && CFGetTypeID(bRef) == CFDictionaryGetTypeID()) {
                CFDictionaryRef bDict = (CFDictionaryRef)bRef;
                int64_t val = 0, bmax = 0;
                if (cfReadInt64(bDict, CFSTR("value"), &val) &&
                    cfReadInt64(bDict, CFSTR("max"), &bmax) && bmax > 0) {
                    int pct = (int)llround(100.0 * (double)val / (double)bmax);
                    if (pct < 0) pct = 0;
                    if (pct > 100) pct = 100;
                    out.backlightValid = YES;
                    out.backlightPct = pct;
                }
            }
        }
        if (dpRef) CFRelease(dpRef);
    }

    struct statfs fs;
    if (statfs("/System/Volumes/Data", &fs) == 0 || statfs("/", &fs) == 0) {
        uint64_t bsize = (uint64_t)fs.f_bsize;
        uint64_t total = (uint64_t)fs.f_blocks * bsize;
        uint64_t avail = (uint64_t)fs.f_bavail * bsize;
        if (total > 0) {
            out.storageValid = YES;
            out.storageTotalBytes = total;
            out.storageAvailBytes = avail;
            out.storageUsedBytes = total > avail ? (total - avail) : 0;
        }
    }

    struct timeval bt = {0};
    size_t btSize = sizeof(bt);
    if (sysctlbyname("kern.boottime", &bt, &btSize, NULL, 0) == 0 && bt.tv_sec > 0) {
        time_t nowSec = time(NULL);
        if (nowSec > bt.tv_sec) {
            out.uptimeValid = YES;
            out.uptimeSeconds = (uint64_t)(nowSec - bt.tv_sec);
        }
    }
    (void)readSysctlStr("kern.osrelease", out.kernelRelease, sizeof(out.kernelRelease));

    io_service_t usbHost = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("Sm8750UsbHost"));
    if (usbHost) {
        int64_t step = 0;
        if (regReadInt64(usbHost, CFSTR("sm8750-usbhost-last-step"), &step) && step > 0 && step < 256) {
            out.lastResetUsbStep = (uint32_t)step;
        }
        IOObjectRelease(usbHost);
    }

    return out;
}

- (ErhaiPowerSample)readPowerFull:(BOOL)full {
    ErhaiPowerSample out = {0};
    out.timeToFullMin = 65535;
    out.timeToEmptyMin = 65535;

    if (!_battery) {
        _battery = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("AppleSmartBattery"));
    }
    io_service_t batt = _battery;
    if (!batt) return out;

    BOOL rawExt = NO, ext = NO;
    BOOL hasRawExt = regReadBool(batt, CFSTR("AppleRawExternalConnected"), &rawExt);
    BOOL hasExt = regReadBool(batt, CFSTR(kIOPMPSExternalConnectedKey), &ext);
    out.externalConnected = hasExt ? ext : rawExt;
    out.online = hasRawExt ? rawExt : ext;
    (void)regReadBool(batt, CFSTR(kIOPMPSIsChargingKey), &out.charging);
    (void)regReadBool(batt, CFSTR("FullyCharged"), &out.fullyCharged);

    CFTypeRef telRef = IORegistryEntryCreateCFProperty(batt, CFSTR("PowerTelemetryData"), kCFAllocatorDefault, 0);
    if (telRef && CFGetTypeID(telRef) == CFDictionaryGetTypeID()) {
        CFDictionaryRef tel = (CFDictionaryRef)telRef;
        int64_t vin = 0, iin = 0, pin = 0, pbatt = 0, load = 0;
        BOOL hasPin = cfReadInt64(tel, CFSTR("SystemPowerIn"), &pin);
        BOOL hasBatt = cfReadInt64(tel, CFSTR("BatteryPower"), &pbatt);
        BOOL hasLoad = cfReadInt64(tel, CFSTR("SystemLoad"), &load);
        if (cfReadInt64(tel, CFSTR("SystemVoltageIn"), &vin) && vin > 0) out.systemVoltageInMv = (uint32_t)vin;
        if (cfReadInt64(tel, CFSTR("SystemCurrentIn"), &iin) && iin > 0) out.systemCurrentInMa = (uint32_t)iin;
        if (hasPin && pin > 0) out.systemPowerInMw = (uint64_t)pin;
        if (hasBatt) out.batteryPowerMw = pbatt;
        if (hasLoad && load > 0) out.systemLoadMw = (uint64_t)load;
        out.telemetryValid = hasPin || hasBatt || hasLoad;
    }
    if (telRef) CFRelease(telRef);

    out.valid = hasRawExt || hasExt || out.telemetryValid;

    if (full) {
        int64_t curCap = 0, maxCap = 100, volt = 0, amp = 0, temp = 0, ttf = 65535, tte = 65535;
        if (regReadInt64(batt, CFSTR(kIOPMPSCurrentCapacityKey), &curCap)) {
            if (regReadInt64(batt, CFSTR(kIOPMPSMaxCapacityKey), &maxCap) && maxCap > 0 && maxCap != 100) {
                out.percent = (int)((curCap * 100 + maxCap / 2) / maxCap);
            } else {
                out.percent = (int)curCap;
            }
            if (out.percent < 0) out.percent = 0;
            if (out.percent > 100) out.percent = 100;
            out.valid = YES;
        }
        if (regReadInt64(batt, CFSTR(kIOPMPSVoltageKey), &volt) && volt > 0) {
            out.voltageMv = (int)volt;
        }
        if (regReadInt64(batt, CFSTR("InstantAmperage"), &amp) ||
            regReadInt64(batt, CFSTR(kIOPMPSAmperageKey), &amp)) {
            out.amperageMa = (int)signExtend32IfNeeded(amp);
        }
        if (regReadInt64(batt, CFSTR("Temperature"), &temp)) {
            out.temperatureC = (double)signExtend32IfNeeded(temp) / 100.0;
            if (out.temperatureC > -40.0 && out.temperatureC < 120.0) {
                out.temperatureValid = YES;
            }
        }
        if (regReadInt64(batt, CFSTR("AvgTimeToFull"), &ttf) && ttf > 0 && ttf < 65535) {
            out.timeToFullMin = (unsigned)ttf;
        }
        if (regReadInt64(batt, CFSTR("AvgTimeToEmpty"), &tte) && tte > 0 && tte < 65535) {
            out.timeToEmptyMin = (unsigned)tte;
        }
        CFTypeRef adRef = IORegistryEntryCreateCFProperty(batt, CFSTR(kIOPMPSAdapterDetailsKey), kCFAllocatorDefault, 0);
        if (adRef && CFGetTypeID(adRef) == CFDictionaryGetTypeID()) {
            CFDictionaryRef ad = (CFDictionaryRef)adRef;
            int64_t watts = 0;
            if (cfReadInt64(ad, CFSTR(kIOPMPSAdapterDetailsWattsKey), &watts) && watts > 0) {
                out.adapterWatts = (uint32_t)watts;
            }
            CFTypeRef descRef = CFDictionaryGetValue(ad, CFSTR(kIOPMPSAdapterDetailsDescriptionKey));
            if (descRef && CFGetTypeID(descRef) == CFStringGetTypeID()) {
                CFStringGetCString((CFStringRef)descRef, out.adapterDescription,
                                   sizeof(out.adapterDescription), kCFStringEncodingUTF8);
            }
        }
        if (adRef) CFRelease(adRef);
    }

    return out;
}

@end
