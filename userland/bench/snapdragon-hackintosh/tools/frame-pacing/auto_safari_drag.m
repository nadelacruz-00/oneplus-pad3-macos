// SPDX-License-Identifier: BSD-2-Clause-Patent
/*
 * auto_safari_drag.m: Real Safari window drag & frame-pacing capture tool.
 *
 * Locates the frontmost Safari window via CGWindowListCopyWindowInfo, moves it
 * smoothly along an elliptical trajectory at up to display refresh rate via
 * direct AppleEvent (kAESetData 'pbnd' -> Safari front window, < 0.5 ms per IPC),
 * and records CADisplayLink / CVDisplayLink frame intervals into report.py JSON.
 */

#import <Cocoa/Cocoa.h>
#import <Carbon/Carbon.h>
#import <CoreGraphics/CoreGraphics.h>
#import <CoreVideo/CoreVideo.h>
#import <QuartzCore/QuartzCore.h>
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

@interface SafariDragRunner : NSObject {
@public
    CVDisplayLinkRef _cvLink;
    atomic_bool _stopping;
    atomic_ullong _dragEvents;
    atomic_ullong _dragFailEvents;
}
@property (nonatomic, strong) NSWindow *probeWindow;
@property (nonatomic, strong) CADisplayLink *caLink;
@property (nonatomic, strong) dispatch_queue_t dragQueue;
@property (nonatomic, strong) dispatch_source_t dragTimer;
@property (nonatomic, strong) NSMutableArray<NSNumber *> *intervalsMs;
@property (nonatomic, copy) NSString *outPath;
@property (nonatomic, copy) NSString *label;
@property (nonatomic, assign) double seconds;
@property (nonatomic, assign) BOOL doDrag;
@property (nonatomic, assign) pid_t safariPid;
@property (nonatomic, assign) NSRect initialWinRect;
@property (nonatomic, assign) NSRect midWinRect;
@property (nonatomic, assign) BOOL midCaptured;
@property (nonatomic, assign) double ampX;
@property (nonatomic, assign) double ampY;
@property (nonatomic, assign) uint64_t startNs;
@property (nonatomic, assign) uint64_t lastFrameNs;
- (void)recordTickAtNs:(uint64_t)now;
@end

static BOOL findSafariWindowBounds(CGRect *outRect, uint32_t *outWinId, pid_t *outPid) {
    CFArrayRef list = CGWindowListCopyWindowInfo(
        kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements,
        kCGNullWindowID);
    if (!list) return NO;
    BOOL found = NO;
    double bestArea = 0.0;
    CFIndex count = CFArrayGetCount(list);
    for (CFIndex i = 0; i < count; i++) {
        NSDictionary *info = (__bridge NSDictionary *)CFArrayGetValueAtIndex(list, i);
        NSString *owner = info[(NSString *)kCGWindowOwnerName];
        NSNumber *layer = info[(NSString *)kCGWindowLayer];
        if (!owner || !layer || layer.intValue != 0) continue;
        if (![owner isEqualToString:@"Safari"] && ![owner isEqualToString:@"Safari浏览器"])
            continue;
        NSDictionary *bdict = info[(NSString *)kCGWindowBounds];
        CGRect r = CGRectZero;
        if (bdict && CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)bdict, &r)) {
            double area = r.size.width * r.size.height;
            if (r.size.width >= 300.0 && r.size.height >= 200.0 && area > bestArea) {
                bestArea = area;
                *outRect = r;
                NSNumber *wid = info[(NSString *)kCGWindowNumber];
                if (outWinId) *outWinId = wid ? wid.unsignedIntValue : 0u;
                NSNumber *pid = info[(NSString *)kCGWindowOwnerPID];
                if (outPid) *outPid = pid ? (pid_t)pid.intValue : 0;
                found = YES;
            }
        }
    }
    CFRelease(list);
    return found;
}

static BOOL setSafariWindowBoundsAE(pid_t safariPid, int16_t left, int16_t top, int16_t right, int16_t bottom) {
    if (safariPid <= 0) return NO;
    AEAddressDesc targetDesc;
    OSStatus err = AECreateDesc(typeKernelProcessID, &safariPid, sizeof(safariPid), &targetDesc);
    if (err != noErr) return NO;

    AppleEvent ae, reply;
    AEInitializeDesc(&ae);
    AEInitializeDesc(&reply);

    err = AECreateAppleEvent(kAECoreSuite, kAESetData, &targetDesc, kAutoGenerateReturnID, kAnyTransactionID, &ae);
    AEDisposeDesc(&targetDesc);
    if (err != noErr) return NO;

    // Build object specifier: property 'pbnd' of window 1 of application
    AEDesc nullDesc;
    AEInitializeDesc(&nullDesc);
    int32_t one = 1;
    AEDesc indexDesc;
    AECreateDesc(typeSInt32, &one, sizeof(one), &indexDesc);

    AEDesc winSpec;
    err = CreateObjSpecifier(cWindow, &nullDesc, formAbsolutePosition, &indexDesc, YES, &winSpec);
    if (err != noErr) {
        AEDisposeDesc(&ae);
        return NO;
    }

    DescType pbnd = 'pbnd';
    AEDesc propKeyDesc;
    AECreateDesc(typeType, &pbnd, sizeof(pbnd), &propKeyDesc);

    AEDesc propSpec;
    err = CreateObjSpecifier(cProperty, &winSpec, formPropertyID, &propKeyDesc, YES, &propSpec);
    if (err != noErr) {
        AEDisposeDesc(&ae);
        return NO;
    }

    AEPutParamDesc(&ae, keyDirectObject, &propSpec);
    AEDisposeDesc(&propSpec);

    // QuickDraw rect order in AppleScript bounds: {left, top, right, bottom} as list or typeQDRectangle (top, left, bottom, right)
    Rect qdRect = { top, left, bottom, right };
    AEDesc rectDesc;
    AECreateDesc(typeQDRectangle, &qdRect, sizeof(qdRect), &rectDesc);
    AEPutParamDesc(&ae, keyAEData, &rectDesc);
    AEDisposeDesc(&rectDesc);

    err = AESendMessage(&ae, &reply, kAEWaitReply | kAENeverInteract, 60);
    AEDisposeDesc(&ae);
    AEDisposeDesc(&reply);
    return (err == noErr);
}

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
static CVReturn cvCb(CVDisplayLinkRef dl, const CVTimeStamp *inNow, const CVTimeStamp *outT,
                     CVOptionFlags fi, CVOptionFlags *fo, void *ctx) {
    (void)dl; (void)inNow; (void)outT; (void)fi; (void)fo;
    SafariDragRunner *r = (__bridge SafariDragRunner *)ctx;
    if (!r || atomic_load_explicit(&r->_stopping, memory_order_acquire))
        return kCVReturnSuccess;
    uint64_t now = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    dispatch_async(dispatch_get_main_queue(), ^{
        [r recordTickAtNs:now];
    });
    return kCVReturnSuccess;
}

@implementation SafariDragRunner

- (void)recordTickAtNs:(uint64_t)now {
    if (atomic_load_explicit(&_stopping, memory_order_acquire))
        return;
    if (self.lastFrameNs != 0 && now > self.lastFrameNs) {
        double dtMs = (double)(now - self.lastFrameNs) / 1e6;
        [self.intervalsMs addObject:@(dtMs)];
    }
    self.lastFrameNs = now;
    double elapsed = (double)(now - self.startNs) / 1e9;
    if (!self.midCaptured && elapsed >= self.seconds * 0.45) {
        CGRect mr = CGRectZero;
        if (findSafariWindowBounds(&mr, NULL, NULL)) {
            self.midWinRect = NSMakeRect(mr.origin.x, mr.origin.y, mr.size.width, mr.size.height);
            self.midCaptured = YES;
        }
    }
    if (elapsed >= self.seconds) {
        [self finishAndExit];
    }
}

- (void)dragTick {
    if (atomic_load_explicit(&_stopping, memory_order_acquire))
        return;
    uint64_t now = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    double elapsed = (double)(now - self.startNs) / 1e9;
    if (elapsed >= self.seconds)
        return;
    double ang = elapsed * 2.8;
    int16_t nx = (int16_t)llround(self.initialWinRect.origin.x + self.ampX * sin(ang));
    int16_t ny = (int16_t)llround(self.initialWinRect.origin.y + self.ampY * (1.0 - cos(ang * 1.25)));
    if (ny < 46) ny = 46;
    int16_t nr = (int16_t)(nx + (int16_t)llround(self.initialWinRect.size.width));
    int16_t nb = (int16_t)(ny + (int16_t)llround(self.initialWinRect.size.height));
    if (setSafariWindowBoundsAE(self.safariPid, nx, ny, nr, nb)) {
        atomic_fetch_add_explicit(&_dragEvents, 1ULL, memory_order_relaxed);
    } else {
        atomic_fetch_add_explicit(&_dragFailEvents, 1ULL, memory_order_relaxed);
    }
}

- (void)onCaLink:(CADisplayLink *)link {
    (void)link;
    [self recordTickAtNs:clock_gettime_nsec_np(CLOCK_UPTIME_RAW)];
}

- (void)finishAndExit {
    if (atomic_exchange_explicit(&_stopping, true, memory_order_acq_rel))
        return;
    if (self.dragTimer) {
        dispatch_source_cancel(self.dragTimer);
        self.dragTimer = nil;
    }
    if (self.caLink) {
        [self.caLink invalidate];
        self.caLink = nil;
    }
    if (_cvLink) {
        CVDisplayLinkStop(_cvLink);
        CVDisplayLinkRelease(_cvLink);
        _cvLink = NULL;
    }
    if (self.doDrag && self.safariPid > 0) {
        int16_t ix = (int16_t)llround(self.initialWinRect.origin.x);
        int16_t iy = (int16_t)llround(self.initialWinRect.origin.y);
        int16_t ir = (int16_t)(ix + (int16_t)llround(self.initialWinRect.size.width));
        int16_t ib = (int16_t)(iy + (int16_t)llround(self.initialWinRect.size.height));
        dispatch_sync(self.dragQueue, ^{
            setSafariWindowBoundsAE(self.safariPid, ix, iy, ir, ib);
        });
        usleep(120000);
    }

    CGRect endRect = CGRectZero;
    findSafariWindowBounds(&endRect, NULL, NULL);

    NSDictionary *jsonObj = @{
        @"kind": @"raf",
        @"label": self.label ?: @"safari-drag",
        @"workload": @"safari-window-drag",
        @"user_agent": @"auto_safari_drag/CADisplayLink",
        @"intervals_ms": self.intervalsMs ?: @[],
    };
    NSData *data = [NSJSONSerialization dataWithJSONObject:jsonObj options:0 error:nil];
    if (data && self.outPath.length > 0) {
        [data writeToFile:self.outPath atomically:YES];
    }

    printf("auto_safari_drag: frames=%lu drag_ok=%llu drag_fail=%llu init_xy=(%.0f,%.0f,%.0fx%.0f) mid_xy=(%.0f,%.0f) end_xy=(%.0f,%.0f) out=%s\n",
           (unsigned long)self.intervalsMs.count,
           (unsigned long long)atomic_load_explicit(&_dragEvents, memory_order_relaxed),
           (unsigned long long)atomic_load_explicit(&_dragFailEvents, memory_order_relaxed),
           self.initialWinRect.origin.x, self.initialWinRect.origin.y,
           self.initialWinRect.size.width, self.initialWinRect.size.height,
           self.midWinRect.origin.x, self.midWinRect.origin.y,
           endRect.origin.x, endRect.origin.y,
           self.outPath.UTF8String);
    fflush(stdout);
    [self.probeWindow close];
    [NSApp terminate:nil];
}

- (void)start {
    self.intervalsMs = [NSMutableArray arrayWithCapacity:(NSUInteger)(self.seconds * 100.0)];
    CGRect sRect = CGRectZero;
    uint32_t wid = 0;
    pid_t pid = 0;
    if (!findSafariWindowBounds(&sRect, &wid, &pid)) {
        fprintf(stderr, "auto_safari_drag: Safari window not found\n");
        exit(2);
    }
    self.safariPid = pid;
    self.initialWinRect = NSMakeRect(sRect.origin.x, sRect.origin.y, sRect.size.width, sRect.size.height);

    NSScreen *scr = [NSScreen mainScreen];
    NSRect vf = scr ? scr.frame : NSMakeRect(0, 0, 1472, 920);
    self.ampX = MAX(60.0, MIN(160.0, (vf.size.width - sRect.size.width) * 0.35));
    self.ampY = MAX(40.0, MIN(90.0, (vf.size.height - sRect.size.height) * 0.28));

    self.probeWindow = [[NSWindow alloc] initWithContentRect:NSMakeRect(4, 4, 2, 2)
                                                   styleMask:NSWindowStyleMaskBorderless
                                                     backing:NSBackingStoreBuffered
                                                       defer:NO];
    self.probeWindow.opaque = NO;
    self.probeWindow.alphaValue = 0.01;
    self.probeWindow.ignoresMouseEvents = YES;
    self.probeWindow.level = NSFloatingWindowLevel;
    [self.probeWindow orderFront:nil];

    self.startNs = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    self.lastFrameNs = 0;

    if ([self.probeWindow respondsToSelector:@selector(displayLinkWithTarget:selector:)]) {
        self.caLink = [self.probeWindow displayLinkWithTarget:self selector:@selector(onCaLink:)];
        [self.caLink addToRunLoop:[NSRunLoop mainRunLoop] forMode:NSRunLoopCommonModes];
    } else {
        CVDisplayLinkCreateWithActiveCGDisplays(&_cvLink);
        CVDisplayLinkSetOutputCallback(_cvLink, cvCb, (__bridge void *)self);
        CVDisplayLinkStart(_cvLink);
    }
    if (self.doDrag) {
        self.dragQueue = dispatch_queue_create("org.x1e.safari.drag", DISPATCH_QUEUE_SERIAL);
        self.dragTimer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, self.dragQueue);
        uint64_t intervalNs = 1000000000ULL / 90ULL;
        dispatch_source_set_timer(self.dragTimer, dispatch_time(DISPATCH_TIME_NOW, 0), intervalNs, 200000ULL);
        __weak typeof(self) ws = self;
        dispatch_source_set_event_handler(self.dragTimer, ^{
            [ws dragTick];
        });
        dispatch_resume(self.dragTimer);
    }
}

@end

int main(int argc, const char *argv[]) {
    double seconds = 15.0;
    BOOL doDrag = YES;
    BOOL printBounds = NO;
    const char *outPath = "/tmp/safari-drag.json";
    const char *label = "safari-drag";

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--seconds") == 0 && i + 1 < argc) {
            seconds = atof(argv[++i]);
        } else if (strcmp(argv[i], "--out") == 0 && i + 1 < argc) {
            outPath = argv[++i];
        } else if (strcmp(argv[i], "--label") == 0 && i + 1 < argc) {
            label = argv[++i];
        } else if (strcmp(argv[i], "--no-drag") == 0) {
            doDrag = NO;
        } else if (strcmp(argv[i], "--print-bounds") == 0) {
            printBounds = YES;
        }
    }

    if (printBounds) {
        CGRect r = CGRectZero;
        uint32_t wid = 0;
        pid_t pid = 0;
        CGEventRef ev = CGEventCreate(NULL);
        CGPoint cgml = ev ? CGEventGetLocation(ev) : CGPointZero;
        if (ev) CFRelease(ev);
        if (!findSafariWindowBounds(&r, &wid, &pid)) {
            printf("NO_SAFARI mouse_cg=(%.1f,%.1f)\n", cgml.x, cgml.y);
            return 2;
        }
        printf("%.0f %.0f %.0f %.0f %u pid=%d mouse_cg=(%.1f,%.1f)\n",
               r.origin.x, r.origin.y, r.size.width, r.size.height, wid, (int)pid, cgml.x, cgml.y);
        return 0;
    }

    @autoreleasepool {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
        SafariDragRunner *runner = [[SafariDragRunner alloc] init];
        runner.seconds = seconds > 1.0 ? seconds : 15.0;
        runner.outPath = [NSString stringWithUTF8String:outPath];
        runner.label = [NSString stringWithUTF8String:label];
        runner.doDrag = doDrag;
        [runner start];
        [NSApp run];
    }
    return 0;
}
#pragma clang diagnostic pop
