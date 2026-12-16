// SPDX-License-Identifier: BSD-2-Clause-Patent
/*
 * native_window_drag.m: Real AppKit NSWindow + NSVisualEffectView drag benchmark.
 * Moves a real translucent glass window smoothly across the screen using
 * CVDisplayLink (default), CADisplayLink, or a dispatch timer (--sync),
 * exercising SkyLight/WindowServer window movement, backdrop blur, and DPU scanout.
 *
 * Build on macOS:
 *   clang -O2 -Wall -Wextra -fobjc-arc -framework Cocoa -framework CoreVideo -framework QuartzCore native_window_drag.m -o native_window_drag
 */

#import <Cocoa/Cocoa.h>
#import <CoreVideo/CoreVideo.h>
#import <QuartzCore/QuartzCore.h>
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum : int {
    SyncModeCVDisplayLink = 0,
    SyncModeCADisplayLink = 1,
    SyncModeTimer = 2,
} DragSyncMode;

static const char *syncModeName(DragSyncMode mode) {
    switch (mode) {
    case SyncModeCVDisplayLink: return "cvdisplaylink";
    case SyncModeCADisplayLink: return "cadisplaylink";
    case SyncModeTimer: return "timer";
    }
    return "unknown";
}

@interface DragBenchController : NSObject {
@public
    CVDisplayLinkRef _displayLink;
    atomic_bool _stepQueued;
    atomic_bool _stopping;
    atomic_ullong _callbacks;
    atomic_ullong _droppedCb;
}
@property (nonatomic, strong) NSWindow *window;
@property (nonatomic, strong) NSTextField *label;
@property (nonatomic, strong) dispatch_source_t timer;
@property (nonatomic, strong) CADisplayLink *caDisplayLink;
@property (nonatomic, assign) DragSyncMode syncMode;
@property (nonatomic, assign) BOOL updateLabel;
@property (nonatomic, assign) double hz;
@property (nonatomic, assign) double linkHz;
@property (nonatomic, strong) NSScreen *targetScreen;
@property (nonatomic, assign) double seconds;
@property (nonatomic, assign) uint64_t startNs;
@property (nonatomic, assign) uint64_t frames;
@property (nonatomic, assign) NSRect safeBounds;
- (void)step;
@end

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
static CVReturn cvDisplayLinkCallback(CVDisplayLinkRef displayLink,
                                      const CVTimeStamp *inNow,
                                      const CVTimeStamp *inOutputTime,
                                      CVOptionFlags flagsIn,
                                      CVOptionFlags *flagsOut,
                                      void *displayLinkContext) {
    (void)displayLink;
    (void)inNow;
    (void)inOutputTime;
    (void)flagsIn;
    (void)flagsOut;
    DragBenchController *ctrl = (__bridge DragBenchController *)displayLinkContext;
    if (!ctrl || atomic_load_explicit(&ctrl->_stopping, memory_order_acquire))
        return kCVReturnSuccess;
    atomic_fetch_add_explicit(&ctrl->_callbacks, 1ULL, memory_order_relaxed);
    if (atomic_exchange_explicit(&ctrl->_stepQueued, true, memory_order_acq_rel)) {
        atomic_fetch_add_explicit(&ctrl->_droppedCb, 1ULL, memory_order_relaxed);
        return kCVReturnSuccess;
    }
    dispatch_async(dispatch_get_main_queue(), ^{
        atomic_store_explicit(&ctrl->_stepQueued, false, memory_order_release);
        if (!atomic_load_explicit(&ctrl->_stopping, memory_order_acquire))
            [ctrl step];
    });
    return kCVReturnSuccess;
}
#pragma clang diagnostic pop

@implementation DragBenchController

- (void)startWithSyncMode:(DragSyncMode)syncMode
                       hz:(double)hz
                  seconds:(double)seconds
              updateLabel:(BOOL)updateLabel {
    self.syncMode = syncMode;
    self.hz = hz > 1.0 ? hz : 90.0;
    self.seconds = seconds > 0.5 ? seconds : 20.0;
    self.updateLabel = updateLabel;
    self.linkHz = 0.0;
    _displayLink = NULL;
    atomic_init(&_stepQueued, false);
    atomic_init(&_stopping, false);
    atomic_init(&_callbacks, 0ULL);
    atomic_init(&_droppedCb, 0ULL);

    NSScreen *screen = self.targetScreen ?: [NSScreen mainScreen];
    NSRect vf = screen ? screen.visibleFrame : NSMakeRect(0, 0, 1472, 920);
    CGFloat w = 640.0, h = 480.0;
    if (vf.size.width < w + 80.0) w = vf.size.width * 0.5;
    if (vf.size.height < h + 80.0) h = vf.size.height * 0.5;
    self.safeBounds = NSMakeRect(vf.origin.x + 20.0, vf.origin.y + 20.0,
                                 MAX(40.0, vf.size.width - w - 40.0),
                                 MAX(40.0, vf.size.height - h - 40.0));

    NSRect initRect = NSMakeRect(self.safeBounds.origin.x + self.safeBounds.size.width * 0.5,
                                 self.safeBounds.origin.y + self.safeBounds.size.height * 0.5,
                                 w, h);
    NSWindowStyleMask mask = NSWindowStyleMaskTitled | NSWindowStyleMaskResizable | NSWindowStyleMaskFullSizeContentView;
    self.window = [[NSWindow alloc] initWithContentRect:initRect
                                              styleMask:mask
                                                backing:NSBackingStoreBuffered
                                                  defer:NO];
    self.window.title = @"X1E Native Window Drag Benchmark";
    self.window.titlebarAppearsTransparent = YES;
    self.window.releasedWhenClosed = NO;

    NSVisualEffectView *vev = [[NSVisualEffectView alloc] initWithFrame:NSMakeRect(0, 0, w, h)];
    vev.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    vev.blendingMode = NSVisualEffectBlendingModeBehindWindow;
    vev.material = NSVisualEffectMaterialHUDWindow;
    vev.state = NSVisualEffectStateActive;

    self.label = [NSTextField labelWithString:@"Native NSWindow + Liquid Glass Drag..."];
    self.label.font = [NSFont monospacedSystemFontOfSize:18.0 weight:NSFontWeightMedium];
    self.label.frame = NSMakeRect(24.0, h * 0.5 - 20.0, w - 48.0, 40.0);
    self.label.autoresizingMask = NSViewWidthSizable;
    [vev addSubview:self.label];

    self.window.contentView = vev;
    [self.window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];

    self.startNs = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    self.frames = 0;

    if (self.syncMode == SyncModeCVDisplayLink) {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        CGDirectDisplayID did = kCGDirectMainDisplay;
        NSNumber *num = screen.deviceDescription[@"NSScreenNumber"];
        if (num)
            did = (CGDirectDisplayID)[num unsignedIntValue];
        CVReturn rc = CVDisplayLinkCreateWithCGDisplay(did, &_displayLink);
        if (rc != kCVReturnSuccess || !_displayLink)
            rc = CVDisplayLinkCreateWithActiveCGDisplays(&_displayLink);
        if (rc != kCVReturnSuccess || !_displayLink) {
            fprintf(stderr, "native_window_drag: CVDisplayLinkCreate failed (%d)\n", rc);
            [self.window close];
            [NSApp terminate:nil];
            return;
        }
        double actualSec = CVDisplayLinkGetActualOutputVideoRefreshPeriod(_displayLink);
        if (actualSec > 0.0) {
            self.linkHz = 1.0 / actualSec;
        } else {
            CVTime nom = CVDisplayLinkGetNominalOutputVideoRefreshPeriod(_displayLink);
            if (!(nom.flags & kCVTimeIsIndefinite) && nom.timeScale > 0 && nom.timeValue > 0)
                self.linkHz = (double)nom.timeScale / (double)nom.timeValue;
        }
        CVDisplayLinkSetOutputCallback(_displayLink, cvDisplayLinkCallback, (__bridge void *)self);
        rc = CVDisplayLinkStart(_displayLink);
        if (rc != kCVReturnSuccess) {
            fprintf(stderr, "native_window_drag: CVDisplayLinkStart failed (%d)\n", rc);
            CVDisplayLinkRelease(_displayLink);
            _displayLink = NULL;
            [self.window close];
            [NSApp terminate:nil];
            return;
        }
#pragma clang diagnostic pop
    } else if (self.syncMode == SyncModeCADisplayLink) {
        if (![self.window respondsToSelector:@selector(displayLinkWithTarget:selector:)]) {
            fprintf(stderr, "native_window_drag: NSWindow displayLinkWithTarget:selector: unavailable\n");
            [self.window close];
            [NSApp terminate:nil];
            return;
        }
        self.caDisplayLink = [self.window displayLinkWithTarget:self selector:@selector(onCADisplayLink:)];
        [self.caDisplayLink addToRunLoop:[NSRunLoop mainRunLoop] forMode:NSRunLoopCommonModes];
        if (self.caDisplayLink.targetTimestamp > self.caDisplayLink.timestamp)
            self.linkHz = 1.0 / (self.caDisplayLink.targetTimestamp - self.caDisplayLink.timestamp);
    } else {
        uint64_t intervalNs = (uint64_t)(1000000000.0 / self.hz);
        self.linkHz = self.hz;
        self.timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, dispatch_get_main_queue());
        dispatch_source_set_timer(self.timer,
                                  dispatch_time(DISPATCH_TIME_NOW, (int64_t)intervalNs),
                                  intervalNs,
                                  200000ULL);
        __weak typeof(self) weakSelf = self;
        dispatch_source_set_event_handler(self.timer, ^{
            [weakSelf step];
        });
        dispatch_resume(self.timer);
    }
}

- (void)onCADisplayLink:(CADisplayLink *)link {
    atomic_fetch_add_explicit(&_callbacks, 1ULL, memory_order_relaxed);
    if (self.linkHz <= 0.0 && link.targetTimestamp > link.timestamp)
        self.linkHz = 1.0 / (link.targetTimestamp - link.timestamp);
    [self step];
}

- (void)stopAndExitWithElapsed:(double)elapsed {
    if (atomic_exchange_explicit(&_stopping, true, memory_order_acq_rel))
        return;
    if (self.timer) {
        dispatch_source_cancel(self.timer);
        self.timer = nil;
    }
    if (self.caDisplayLink) {
        [self.caDisplayLink invalidate];
        self.caDisplayLink = nil;
    }
    if (_displayLink) {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        CVDisplayLinkStop(_displayLink);
        CVDisplayLinkRelease(_displayLink);
#pragma clang diagnostic pop
        _displayLink = NULL;
    }
    double avgHz = elapsed > 0.0 ? (double)self.frames / elapsed : 0.0;
    unsigned long long cbs = atomic_load_explicit(&_callbacks, memory_order_relaxed);
    unsigned long long drops = atomic_load_explicit(&_droppedCb, memory_order_relaxed);
    printf("native_window_drag: sync=%s frames=%llu callbacks=%llu dropped_cb=%llu elapsed=%.3fs target_hz=%.1f link_hz=%.3f step_hz=%.2f\n",
           syncModeName(self.syncMode), (unsigned long long)self.frames, cbs, drops,
           elapsed, self.hz, self.linkHz, avgHz);
    fflush(stdout);
    [self.window close];
    [NSApp terminate:nil];
}

- (void)step {
    if (atomic_load_explicit(&_stopping, memory_order_acquire))
        return;
    uint64_t now = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    double elapsed = (double)(now - self.startNs) / 1e9;
    if (elapsed >= self.seconds) {
        [self stopAndExitWithElapsed:elapsed];
        return;
    }
    self.frames++;
    double angle = elapsed * 2.4;
    double cx = self.safeBounds.origin.x + self.safeBounds.size.width * (0.5 + 0.42 * cos(angle));
    double cy = self.safeBounds.origin.y + self.safeBounds.size.height * (0.5 + 0.42 * sin(angle * 1.3));
    [self.window setFrameOrigin:NSMakePoint(round(cx), round(cy))];
    if (self.updateLabel && (self.frames % 15) == 0) {
        self.label.stringValue = [NSString stringWithFormat:@"Native Drag %.1f / %.0f s  frames=%llu",
                                  elapsed, self.seconds, (unsigned long long)self.frames];
    }
}

@end

int main(int argc, const char *argv[]) {
    DragSyncMode syncMode = SyncModeCVDisplayLink;
    BOOL updateLabel = YES;
    BOOL external = NO;
    double hz = 90.0;
    double seconds = 20.0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--hz") == 0 && i + 1 < argc) {
            hz = atof(argv[++i]);
        } else if (strcmp(argv[i], "--seconds") == 0 && i + 1 < argc) {
            seconds = atof(argv[++i]);
        } else if (strcmp(argv[i], "--sync") == 0 && i + 1 < argc) {
            const char *m = argv[++i];
            if (strcmp(m, "cvdisplaylink") == 0) syncMode = SyncModeCVDisplayLink;
            else if (strcmp(m, "cadisplaylink") == 0) syncMode = SyncModeCADisplayLink;
            else if (strcmp(m, "timer") == 0) syncMode = SyncModeTimer;
            else {
                fprintf(stderr, "unknown --sync mode: %s\n", m);
                return 2;
            }
        } else if (strcmp(argv[i], "--external") == 0) {
            external = YES;
        } else if (strcmp(argv[i], "--no-label-update") == 0) {
            updateLabel = NO;
        }
    }
    @autoreleasepool {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
        DragBenchController *ctrl = [[DragBenchController alloc] init];
        if (external) {
            for (NSScreen *screen in NSScreen.screens) {
                CGDirectDisplayID display = [screen.deviceDescription[@"NSScreenNumber"] unsignedIntValue];
                if (CGDisplayIsBuiltin(display) || CGDisplayIsInMirrorSet(display) ||
                    !CGDisplayIsActive(display)) continue;
                ctrl.targetScreen = screen;
                printf("external id=%u name=%s bounds=%s\n", display, screen.localizedName.UTF8String,
                       NSStringFromRect(screen.frame).UTF8String);
                break;
            }
            if (!ctrl.targetScreen) return 3;
        }
        [ctrl startWithSyncMode:syncMode hz:hz seconds:seconds updateLabel:updateLabel];
        [NSApp run];
    }
    return 0;
}
