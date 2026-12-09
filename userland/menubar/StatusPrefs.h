// SPDX-License-Identifier: BSD-2-Clause-Patent
// User preference keys and value snapshot for ErhaiStatus menu bar and popover.
#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

static NSString *const kPrefShowCpu            = @"ShowCPU";
static NSString *const kPrefShowMemory         = @"ShowMemory";
static NSString *const kPrefShowBarNetwork     = @"ShowBarNetwork";
static NSString *const kPrefShowPower          = @"ShowPower";
static NSString *const kPrefShowPowerOnBattery = @"ShowPowerOnBattery";
static NSString *const kPrefBarNetDualStacked  = @"BarNetDualStacked";

static NSString *const kPrefShowPanelCompute    = @"ShowPanelCompute";
static NSString *const kPrefShowPanelNetwork    = @"ShowPanelNetwork";
static NSString *const kPrefShowPanelPower      = @"ShowPanelPower";
static NSString *const kPrefShowPanelBootSwitch = @"ShowPanelBootSwitch";
static NSString *const kPrefExpandAllDetails    = @"ExpandAllDetails";
static NSString *const kPrefRefreshIntervalSec  = @"RefreshIntervalSec";

typedef struct {
    BOOL showCpu;
    BOOL showMemory;
    BOOL showBarNetwork;
    BOOL showPower;
    BOOL showPowerOnBattery;
    BOOL barNetDualStacked;

    BOOL showPanelCompute;
    BOOL showPanelNetwork;
    BOOL showPanelPower;
    BOOL showPanelBootSwitch;
    BOOL expandAllDetails;
    double refreshIntervalSec;
} ErhaiStatusPrefs;

NS_ASSUME_NONNULL_END
