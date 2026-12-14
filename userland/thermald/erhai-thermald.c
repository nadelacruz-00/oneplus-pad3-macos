// SPDX-License-Identifier: BSD-2-Clause-Patent
// erhai-thermald: event-driven root LaunchDaemon bridging Sm8750Thermal's IORegistry
// "thermal-state" (0..3) property-change notifications to macOS's root-owned
// "com.apple.system.thermalpressurelevel" notify(3) token consumed by Foundation
// ProcessInfo.thermalState and powerd. Zero polling or timers.
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/IOMessage.h>
#include <libkern/OSThermalNotification.h>
#include <notify.h>
#include <os/log.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ThermalNotifyMap.h"

_Static_assert((int)kOSThermalPressureLevelNominal == ERHAI_OSX_THERMAL_PRESSURE_NOMINAL,
               "Nominal OSThermalPressureLevel mismatch");
_Static_assert((int)kOSThermalPressureLevelModerate == ERHAI_OSX_THERMAL_PRESSURE_MODERATE,
               "Moderate OSThermalPressureLevel mismatch");
_Static_assert((int)kOSThermalPressureLevelTrapping == ERHAI_OSX_THERMAL_PRESSURE_TRAPPING,
               "Trapping OSThermalPressureLevel mismatch");
_Static_assert((int)kOSThermalPressureLevelSleeping == ERHAI_OSX_THERMAL_PRESSURE_SLEEPING,
               "Sleeping OSThermalPressureLevel mismatch");

static os_log_t gLog;
static IONotificationPortRef gPort = NULL;
static io_iterator_t gMatchIter = 0;
static io_service_t gService = 0;
static io_object_t gInterest = 0;
static int gNotifyToken = NOTIFY_TOKEN_INVALID;
static uint64_t gLastPressure = ERHAI_THERMAL_PRESSURE_UNKNOWN;
static bool gStderr = false;

static void publish_pressure_level(int64_t rawState, uint64_t pressure)
{
    if (gNotifyToken == NOTIFY_TOKEN_INVALID || !erhai_thermal_pressure_should_post(gLastPressure, pressure)) {
        if (pressure == ERHAI_THERMAL_PRESSURE_UNKNOWN)
            gLastPressure = pressure;
        return;
    }
    const char *key = kOSThermalNotificationPressureLevelName ? kOSThermalNotificationPressureLevelName
                                                              : ERHAI_THERMAL_NOTIFY_NAME;
    const uint32_t setRc = notify_set_state(gNotifyToken, pressure);
    const uint32_t postRc = notify_post(key);
    if (setRc == NOTIFY_STATUS_OK && postRc == NOTIFY_STATUS_OK) {
        gLastPressure = pressure;
        if (gLog)
            os_log(gLog, "thermal-state %lld -> OSThermalPressureLevel %llu",
                   (long long)rawState, (unsigned long long)pressure);
        if (gStderr)
            fprintf(stderr, "erhai-thermald: thermal-state %lld -> pressure %llu\n",
                    (long long)rawState, (unsigned long long)pressure);
    } else {
        if (gLog)
            os_log_error(gLog, "notify update failed (set=%u post=%u)", setRc, postRc);
        if (gStderr)
            fprintf(stderr, "erhai-thermald: notify update failed (set=%u post=%u)\n", setRc, postRc);
    }
}

static void sync_from_service(io_service_t service)
{
    if (!service)
        return;
    CFStringRef keyStr = CFStringCreateWithCString(kCFAllocatorDefault, ERHAI_THERMAL_STATE_PROP,
                                                   kCFStringEncodingUTF8);
    if (!keyStr)
        return;
    CFTypeRef prop = IORegistryEntryCreateCFProperty(service, keyStr, kCFAllocatorDefault, 0);
    CFRelease(keyStr);
    int64_t state = -1;
    if (prop && (CFGetTypeID(prop) != CFNumberGetTypeID() ||
                 !CFNumberGetValue((CFNumberRef)prop, kCFNumberSInt64Type, &state)))
        state = -1;
    if (prop)
        CFRelease(prop);
    publish_pressure_level(state, erhai_thermal_pressure_from_state(state));
}

static void detach_service(void)
{
    if (gInterest) {
        IOObjectRelease(gInterest);
        gInterest = 0;
    }
    if (gService) {
        IOObjectRelease(gService);
        gService = 0;
    }
}

static void on_service_interest(void *refcon, io_service_t service, uint32_t messageType, void *messageArgument)
{
    (void)refcon;
    (void)messageArgument;
    if (messageType == kIOMessageServicePropertyChange) {
        sync_from_service(service);
    } else if (messageType == kIOMessageServiceIsTerminated) {
        detach_service();
        publish_pressure_level(-1, ERHAI_THERMAL_PRESSURE_UNKNOWN);
    }
}

static void on_service_matched(void *refcon, io_iterator_t iterator)
{
    (void)refcon;
    for (io_service_t s; (s = IOIteratorNext(iterator)) != 0;) {
        detach_service();
        gService = s;
        if (gPort) {
            const kern_return_t kr = IOServiceAddInterestNotification(
                gPort, gService, kIOGeneralInterest, on_service_interest, NULL, &gInterest);
            if (kr != KERN_SUCCESS && gLog)
                os_log_error(gLog, "IOServiceAddInterestNotification failed: 0x%x", kr);
        }
        sync_from_service(gService);
    }
}

int main(int argc, char **argv)
{
    bool doOnce = false;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--once") == 0) {
            doOnce = true;
        } else if (strcmp(argv[i], "--stderr") == 0) {
            gStderr = true;
        } else {
            fprintf(stderr, "usage: erhai-thermald [--once] [--stderr]\n");
            return 2;
        }
    }

    gLog = os_log_create("org.erhai.thermald", "daemon");
    const char *key = kOSThermalNotificationPressureLevelName ? kOSThermalNotificationPressureLevelName
                                                              : ERHAI_THERMAL_NOTIFY_NAME;
    const uint32_t regRc = notify_register_check(key, &gNotifyToken);
    if (regRc != NOTIFY_STATUS_OK || gNotifyToken == NOTIFY_TOKEN_INVALID) {
        if (gLog)
            os_log_error(gLog, "notify_register_check(%s) failed: %u", key, regRc);
        if (gStderr)
            fprintf(stderr, "erhai-thermald: notify_register_check(%s) failed: %u\n", key, regRc);
        return 1;
    }

    if (doOnce) {
        io_service_t svc = IOServiceGetMatchingService(kIOMainPortDefault,
                                                       IOServiceMatching(ERHAI_THERMAL_SERVICE_CLASS));
        if (svc) {
            sync_from_service(svc);
            IOObjectRelease(svc);
        }
        notify_cancel(gNotifyToken);
        return 0;
    }

    gPort = IONotificationPortCreate(kIOMainPortDefault);
    if (!gPort) {
        notify_cancel(gNotifyToken);
        return 1;
    }
    CFRunLoopAddSource(CFRunLoopGetCurrent(), IONotificationPortGetRunLoopSource(gPort), kCFRunLoopDefaultMode);

    const kern_return_t kr = IOServiceAddMatchingNotification(
        gPort, kIOFirstPublishNotification, IOServiceMatching(ERHAI_THERMAL_SERVICE_CLASS),
        on_service_matched, NULL, &gMatchIter);
    if (kr != KERN_SUCCESS) {
        IONotificationPortDestroy(gPort);
        notify_cancel(gNotifyToken);
        return 1;
    }
    on_service_matched(NULL, gMatchIter);

    CFRunLoopRun();
    return 0;
}
