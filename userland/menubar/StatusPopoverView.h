// SPDX-License-Identifier: BSD-2-Clause-Patent
// Apple Control Center–style Bento popover view controller for ErhaiStatus:
// Dashboard Mode with Progressive Disclosure ("Expand All Parameters") and
// inline Customize Mode.
#import <AppKit/AppKit.h>
#import "StatusFormat.h"
#import "StatusPrefs.h"
#import "SystemMetrics.h"
#import "UpdateChecker.h"

NS_ASSUME_NONNULL_BEGIN

@class ErhaiStatusPopoverController;

@protocol ErhaiStatusPopoverDelegate <NSObject>
- (void)popoverDidUpdatePrefs:(ErhaiStatusPrefs)prefs;
- (void)popoverDidResetDefaultPrefs;
- (void)popoverRequestOpenProjectURL;
- (void)popoverRequestShowChangelog;
- (void)popoverRequestShowAdminMenuFromView:(NSView *)anchorView;
- (void)popoverRequestSwitchOS:(NSString *)target;
- (void)popoverRequestCancelPendingSwitch;
@end

@interface ErhaiStatusPopoverController : NSViewController

@property (nonatomic, weak, nullable) id<ErhaiStatusPopoverDelegate> delegate;
@property (nonatomic, weak, nullable) NSPopover *owningPopover;
@property (nonatomic, assign, getter=isCustomizeMode) BOOL customizeMode;
@property (nonatomic, assign) BOOL expandAllDetails;

- (instancetype)initWithAppVersion:(NSString *)appVersion
                        macOSLabel:(NSString *)macOSLabel
                       commitShort:(nullable NSString *)commitShort
                             prefs:(ErhaiStatusPrefs)prefs;

- (void)setPrefs:(ErhaiStatusPrefs)prefs;

- (void)updateWithCpu:(ErhaiCpuSample)cpu
         cpuSparkline:(const double *)cpuHistory
             cpuCount:(unsigned)cpuCount
               memory:(ErhaiMemSample)mem
              details:(ErhaiMenuDetails)details
              network:(ErhaiNetSample)net
          rxSparkline:(const double *)rxHistory
          txSparkline:(const double *)txHistory
             netCount:(unsigned)netCount
                power:(ErhaiPowerSample)power
         thermalState:(NSProcessInfoThermalState)thermalState;

- (void)updateBootSwitchHaveLinux:(BOOL)haveLinux
                      haveAndroid:(BOOL)haveAndroid
                      pendingNext:(nullable NSString *)pendingNext;

- (void)updateReleaseState:(ErhaiUpdateState)state
             latestVersion:(nullable NSString *)latestVersion;

@end

NS_ASSUME_NONNULL_END
