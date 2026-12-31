// SPDX-License-Identifier: BSD-2-Clause-Patent
// The on-screen keyboard, one in each login session and one at the login window, started by launchd. It types as a HID keyboard.
// On a desktop it is an input method of the palette kind as well, which works beside the user's own and hears whenever the focus
// enters or leaves a client. Whether there is a real keyboard, or a locked screen, is erhai-osk's business: it sets the mode.
#import <AppKit/AppKit.h>
#import <Carbon/Carbon.h>
#import <InputMethodKit/InputMethodKit.h>
#import <IOKit/hid/IOHIDLib.h>
#import <IOKit/hidsystem/IOHIDUserDevice.h>
#import <QuartzCore/QuartzCore.h>
#include <fcntl.h>
#include <mach/mach_time.h>
#include <notify.h>
#include "OskPolicy.h"
#import "ScreenshotKeys.h"
#include "TouchKeys.h"

// From one field to the next the focus leaves and enters, up to 0.26 s apart on this tablet: the keyboard waits that long to lower.
static const NSTimeInterval kNextField = 0.3;
// The system ignores a caps lock shorter than 75 ms (IOHIDFamily IOHIDKeyboardFilter.mm, kCapsLockDelayMS).
static const NSTimeInterval kCapsLockHold = 0.1;

@interface NSEvent (ErhaiTouchKeyboard)
// Tells when a finger comes down in another process.
+ (id)addBackgroundTouchMonitorWithHandler:(void (^)(void))handler;
@end

// Exported by HIToolbox. TISEnableInputSource asks the user for an input method that is not the system's; option 2 enables it
// directly (macOS 27.3, TSMEnableInputSourceWithOptions).
extern OSStatus TISEnableInputSourceWithOptions(TISInputSourceRef source, uint32_t options);

// SkyLight's.
extern int SLSMainConnectionID(void);
extern uint64_t SLSSpaceCreate(int connection, int one, int zero);
extern CGError SLSSpaceSetAbsoluteLevel(int connection, uint64_t space, int level);
extern CGError SLSShowSpaces(int connection, CFArrayRef spaces);
extern CGError SLSSpaceAddWindowsAndRemoveFromSpaces(int connection, uint64_t space, CFArrayRef windows, int kinds);

// The lock screen is in a space at absolute level 300 (loginwindow, kSLSSpaceAbsoluteLevelScreenLock), before every window of
// the desktop's, whatever that window's own level.
static void putAboveLockScreen(NSArray<NSWindow *> *windows) {
    const int connection = SLSMainConnectionID();
    const uint64_t space = SLSSpaceCreate(connection, 1, 0);
    SLSSpaceSetAbsoluteLevel(connection, space, 400);
    SLSShowSpaces(connection, (__bridge CFArrayRef)@[@(space)]);
    SLSSpaceAddWindowsAndRemoveFromSpaces(connection, space, (__bridge CFArrayRef)[windows valueForKey:@"windowNumber"], 7);
}

static OSStatus selectAsInputMethod(void) {
    CFDictionaryRef ours = (__bridge CFDictionaryRef)@{(__bridge id)kTISPropertyBundleID: @TOUCH_KEYBOARD_ID};
    NSArray *sources = CFBridgingRelease(TISCreateInputSourceList(ours, true));
    if (!sources.count) {
        TISRegisterInputSource((__bridge CFURLRef)[NSURL fileURLWithPath:@TOUCH_KEYBOARD_APP]);
        sources = CFBridgingRelease(TISCreateInputSourceList(ours, true));
    }
    TISInputSourceRef source = (__bridge TISInputSourceRef)sources.firstObject;
    const OSStatus error = source ? TISEnableInputSourceWithOptions(source, 2) : paramErr;
    return error ? error : TISSelectInputSource(source);
}

// What each key says on the current keyboard layout, with these modifiers of HIToolbox down.
static NSArray<NSString *> *legendsWith(UInt32 modifiers) {
    TISInputSourceRef source = TISCopyCurrentKeyboardLayoutInputSource();
    CFDataRef layout = TISGetInputSourceProperty(source, kTISPropertyUnicodeKeyLayoutData);
    NSMutableArray *legends = [NSMutableArray new];
    for (unsigned key = 0; key < kTouchKeyCount; ++key) {
        UniChar text[4];
        UniCharCount length = 0;
        UInt32 dead = 0;
        if (layout && kTouchKeys[key].mac != kTouchNoCode)
            UCKeyTranslate((const UCKeyboardLayout *)CFDataGetBytePtr(layout), kTouchKeys[key].mac, kUCKeyActionDown, modifiers >> 8,
                           LMGetKbdType(), kUCKeyTranslateNoDeadKeysMask, &dead, 4, &length, text);
        [legends addObject:kTouchKeys[key].name ? @(kTouchKeys[key].name) : [NSString stringWithCharacters:text length:length]];
    }
    CFRelease(source);
    return legends;
}

static CGDirectDisplayID displayOf(NSScreen *screen) {
    return [screen.deviceDescription[@"NSScreenNumber"] unsignedIntValue];
}

static NSScreen *builtinScreen(void) {
    for (NSScreen *screen in NSScreen.screens)
        if (CGDisplayIsBuiltin(displayOf(screen))) return screen;
    return nil;
}

// What is on the screen: how many fingers, none when it cannot be told, and for one of them where it is, or was when it left.
typedef struct {
    unsigned count;
    BOOL down;
    double x, y;  // from the top left corner of the main display
} Contact;

static CFIndex valueOf(IOHIDDeviceRef device, IOHIDElementRef element) {
    IOHIDValueRef value = NULL;
    return IOHIDDeviceGetValue(device, element, &value) || !value ? 0 : IOHIDValueGetIntegerValue(value);
}

// The report has the axes of the display before it is turned, here 0 to 1. The degrees are clockwise.
static CGPoint turned(CGPoint p, double degrees) {
    switch ((int)degrees) {
        case 90: return CGPointMake(1 - p.y, p.x);
        case 180: return CGPointMake(1 - p.x, 1 - p.y);
        case 270: return CGPointMake(p.y, 1 - p.x);
    }
    return p;
}

// AppKit tells that a finger came down in another application, but not where. The touch screen's last report stays with its HID
// device: reading it asks nothing of the driver, and nothing runs while a finger moves.
static Contact touchScreenContact(void) {
    static IOHIDDeviceRef screen;
    static NSArray *identifiers;  // of the slots a finger can have in the report; 0 is an empty slot's (TouchScreenHid.h)
    Contact now = {0};
    if (!screen) {
        const io_service_t service = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("Sm8750TouchScreen"));
        IOHIDDeviceRef found = service ? IOHIDDeviceCreate(NULL, service) : NULL;
        if (service) IOObjectRelease(service);
        const IOReturn error = found ? IOHIDDeviceOpen(found, kIOHIDOptionsTypeNone) : kIOReturnNoDevice;
        if (error) {
            NSLog(@"no touch screen to read: %#x", error);
            if (found) CFRelease(found);
            return now;
        }
        screen = found;
        NSDictionary *which = @{@kIOHIDElementUsagePageKey: @(kHIDPage_Digitizer),
                                @kIOHIDElementUsageKey: @(kHIDUsage_Dig_ContactIdentifier)};
        identifiers = CFBridgingRelease(IOHIDDeviceCopyMatchingElements(screen, (__bridge CFDictionaryRef)which, kIOHIDOptionsTypeNone));
    }
    const CGDirectDisplayID display = displayOf(builtinScreen());
    const CGRect bounds = CGDisplayBounds(display);
    for (id identifier in identifiers) {
        if (!valueOf(screen, (__bridge IOHIDElementRef)identifier)) continue;
        ++now.count;
        int32_t x = 0, y = 0, max = 0;
        for (id part in (__bridge NSArray *)IOHIDElementGetChildren(IOHIDElementGetParent((__bridge IOHIDElementRef)identifier))) {
            IOHIDElementRef element = (__bridge IOHIDElementRef)part;
            const CFIndex value = valueOf(screen, element);
            switch (IOHIDElementGetUsage(element)) {
                case kHIDUsage_Dig_TipSwitch: now.down = value != 0; break;
                case kHIDUsage_GD_X: x = (int32_t)value; max = (int32_t)IOHIDElementGetLogicalMax(element); break;
                case kHIDUsage_GD_Y: y = (int32_t)value; break;
            }
        }
        const CGPoint place = turned(CGPointMake((double)x / max, (double)y / max), CGDisplayRotation(display));
        now.x = bounds.origin.x + bounds.size.width * place.x;
        now.y = bounds.origin.y + bounds.size.height * place.y;
    }
    return now;
}

static CGFloat topOf(CGFloat y) {
    // AppKit measures from the bottom of the main display.
    return NSMaxY(NSScreen.screens.firstObject.frame) - y;
}

static NSInteger windowAt(Contact finger) {
    return [NSWindow windowNumberAtPoint:NSMakePoint(finger.x, topOf(finger.y)) belowWindowWithWindowNumber:0];
}

static BOOL isWindowOf(NSInteger window, NSString *application) {
    NSArray *found = CFBridgingRelease(CGWindowListCopyWindowInfo(kCGWindowListOptionIncludingWindow, (CGWindowID)window));
    const pid_t owner = [found.firstObject[(__bridge id)kCGWindowOwnerPID] intValue];
    return [[NSRunningApplication runningApplicationWithProcessIdentifier:owner].bundleIdentifier isEqual:application];
}

static id attributeOf(id element, CFStringRef name, CFTypeID type) {
    CFTypeRef value = NULL;
    AXUIElementCopyAttributeValue((__bridge AXUIElementRef)element, name, &value);
    id attribute = CFBridgingRelease(value);
    return value && CFGetTypeID(value) == type ? attribute : nil;
}

// By what is in front there: a toolbar or a menu over the text is not the text.
static enum ErhaiOskPlace placeOf(ErhaiOskLook finger) {
    id everything = CFBridgingRelease(AXUIElementCreateSystemWide());
    id text = attributeOf(everything, kAXFocusedUIElementAttribute, AXUIElementGetTypeID());
    id role = text ? attributeOf(text, kAXRoleAttribute, CFStringGetTypeID()) : nil;
    id box = text ? attributeOf(text, kAXSizeAttribute, AXValueGetTypeID()) : nil;
    CGSize size = CGSizeZero;
    if (box) AXValueGetValue((__bridge AXValueRef)box, kAXValueTypeCGSize, &size);
    AXUIElementRef front = NULL;
    if (![@[(__bridge id)kAXTextFieldRole, (__bridge id)kAXTextAreaRole, (__bridge id)kAXComboBoxRole] containsObject:role ?: @""] ||
        !erhai_osk_holds(size.width, size.height, finger.caret) ||
        AXUIElementCopyElementAtPosition((__bridge AXUIElementRef)everything, (float)finger.x, (float)finger.y, &front) || !front)
        return ERHAI_OSK_UNTOLD;
    for (id part = CFBridgingRelease(front); part; part = attributeOf(part, kAXParentAttribute, AXUIElementGetTypeID()))
        if (CFEqual((__bridge CFTypeRef)part, (__bridge CFTypeRef)text)) return ERHAI_OSK_IN_TEXT;
    return ERHAI_OSK_BESIDE_TEXT;
}

@interface KeyView : NSView
@property TouchPart part;
- (void)touches:(NSEvent *)event;
- (void)forgetFingers;
@end

@interface KeyTouches : NSGestureRecognizer
@end

@interface TouchKeyboardController : IMKInputController
@property BOOL entered;
@end

@interface Keyboard : NSObject <CAAnimationDelegate>
- (void)press:(unsigned)key at:(NSTimeInterval)time;
- (void)lift:(unsigned)key at:(NSTimeInterval)time;
- (void)enter:(TouchKeyboardController *)controller client:(id<IMKTextInput>)client;
- (void)leave:(TouchKeyboardController *)controller;
- (BOOL)isOn:(unsigned)key;
- (NSString *)legend:(unsigned)key;
@end

static Keyboard *keyboard;

@implementation TouchKeyboardController
- (void)activateServer:(id)sender {
    self.entered = YES;
    [keyboard enter:self client:sender];
}

- (void)deactivateServer:(id)sender {
    (void)sender;
    self.entered = NO;
    [keyboard leave:self];
}
@end

// AppKit gives a finger to gesture recognizers only, and to a view without one the clicks it makes of it.
@implementation KeyTouches
- (void)touchesBeganWithEvent:(NSEvent *)event {
    [(KeyView *)self.view touches:event];
    if (self.state == NSGestureRecognizerStatePossible) self.state = NSGestureRecognizerStateBegan;
}

- (void)touchesEndedWithEvent:(NSEvent *)event {
    [(KeyView *)self.view touches:event];
    if (![event touchesMatchingPhase:NSTouchPhaseTouching inView:self.view].count) self.state = NSGestureRecognizerStateEnded;
}

- (void)touchesCancelledWithEvent:(NSEvent *)event {
    [self touchesEndedWithEvent:event];
}
@end

@implementation KeyView {
    NSMutableDictionary<id<NSCopying>, NSNumber *> *fingers;  // the key under each
    NSEvent *seen;
}

- (instancetype)initWithFrame:(NSRect)frame {
    self = [super initWithFrame:frame];
    fingers = [NSMutableDictionary new];
    self.wantsLayer = YES;
    KeyTouches *touches = [[KeyTouches alloc] initWithTarget:nil action:nil];
    touches.allowedTouchTypes = NSTouchTypeMaskDirect;
    [self addGestureRecognizer:touches];
    self.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    return self;
}

- (BOOL)isFlipped {
    return YES;
}

- (void)forgetFingers {
    [fingers removeAllObjects];
}

- (void)lift:(id<NSCopying>)finger at:(NSTimeInterval)time {
    NSNumber *key = fingers[finger];
    if (!key) return;
    [fingers removeObjectForKey:finger];
    [keyboard lift:key.unsignedIntValue at:time];
}

- (void)press:(id<NSCopying>)finger point:(NSPoint)p at:(NSTimeInterval)time {
    const NSSize size = self.bounds.size;
    const unsigned key = touch_hit((float)p.x, (float)p.y, self.part, (float)size.width, (float)size.height);
    [self lift:finger at:time];
    if (key == kTouchKeyCount) return;
    fingers[finger] = @(key);
    [keyboard press:key at:time];
}

// One event can carry a finger that lifts and one that lands, and then comes twice.
- (void)touches:(NSEvent *)event {
    if (event == seen) return;
    seen = event;
    for (NSTouch *t in [event touchesMatchingPhase:NSTouchPhaseEnded | NSTouchPhaseCancelled inView:self])
        [self lift:(id<NSCopying>)t.identity at:event.timestamp];
    for (NSTouch *t in [event touchesMatchingPhase:NSTouchPhaseBegan inView:self])
        [self press:(id<NSCopying>)t.identity point:[t locationInView:self] at:event.timestamp];
}

- (BOOL)acceptsFirstMouse:(NSEvent *)event {
    (void)event;
    return YES;
}

// A pen comes as a mouse, and a mouse may type as well.
- (void)mouseDown:(NSEvent *)event {
    [self press:@"mouse" point:[self convertPoint:event.locationInWindow fromView:nil] at:event.timestamp];
}

- (void)mouseUp:(NSEvent *)event {
    [self lift:@"mouse" at:event.timestamp];
}

- (void)drawRect:(NSRect)dirty {
    const float width = (float)self.bounds.size.width, height = (float)self.bounds.size.height;
    const CGFloat unit = height / kTouchRows;
    [NSColor.unemphasizedSelectedContentBackgroundColor setFill];
    NSRectFill(dirty);
    for (unsigned key = 0; key < kTouchKeyCount; ++key) {
        const TouchRect r = touch_rect(key, self.part, width, height);
        if (!r.w) continue;
        const NSRect cap = NSInsetRect(NSMakeRect(r.x, r.y, r.w, r.h), unit * 0.05, unit * 0.05);
        if (!NSIntersectsRect(cap, dirty)) continue;
        const BOOL on = [keyboard isOn:key];
        [on ? NSColor.controlAccentColor : NSColor.controlColor setFill];
        [[NSBezierPath bezierPathWithRoundedRect:cap xRadius:unit * 0.12 yRadius:unit * 0.12] fill];
        if (kTouchKeys[key].usage == kTouchSpace) continue;

        NSColor *ink = on ? NSColor.alternateSelectedControlTextColor : NSColor.controlTextColor;
        const CGFloat size = unit * (kTouchKeys[key].name ? 0.24 : 0.4);
        if (touch_is_symbol(key)) {
            NSImageSymbolConfiguration *look = [[NSImageSymbolConfiguration configurationWithPointSize:size weight:NSFontWeightRegular]
                configurationByApplyingConfiguration:[NSImageSymbolConfiguration configurationWithHierarchicalColor:ink]];
            NSImage *image = [[NSImage imageWithSystemSymbolName:[keyboard legend:key] accessibilityDescription:nil]
                imageWithSymbolConfiguration:look];
            const NSSize extent = image.size;
            [image drawInRect:NSMakeRect(NSMidX(cap) - extent.width / 2, NSMidY(cap) - extent.height / 2, extent.width, extent.height)
                     fromRect:NSZeroRect operation:NSCompositingOperationSourceOver fraction:1 respectFlipped:YES hints:nil];
        } else {
            NSDictionary *look = @{NSFontAttributeName: [NSFont systemFontOfSize:size], NSForegroundColorAttributeName: ink};
            const NSSize extent = [[keyboard legend:key] sizeWithAttributes:look];
            [[keyboard legend:key] drawAtPoint:NSMakePoint(NSMidX(cap) - extent.width / 2, NSMidY(cap) - extent.height / 2)
                                withAttributes:look];
        }
    }
}
@end

@implementation Keyboard {
    IMKServer *server;
    IOHIDUserDeviceRef device;
    id fingers, pens;  // the monitors of presses in other applications
    int modeToken, seenToken;
    TouchState state;
    NSTimeInterval since[kTouchKeyCount];
    BOOL capsLock;
    NSArray<NSString *> *legends;

    NSStatusItem *item;
    // The whole keyboard or its left half, and the right half.
    NSArray<NSPanel *> *panels;
    NSArray<KeyView *> *views;
    BOOL split;  // wanted; in portrait it is whole all the same
    BOOL shown, atTop;

    ErhaiOskRise rise;
    __weak TouchKeyboardController *focus;  // that of the client that has it
    NSRect caret;                           // where, empty when the client does not tell

    // The last finger, or the pen: how to read it, and how it came down.
    Contact (^contact)(void), press;
    NSInteger under;  // the window that was in front there
}

- (instancetype)init {
    self = [super init];
    const BOOL desktop = getuid() != 0;  // launchd runs the login window's as root
    if (desktop) {
        server = [[IMKServer alloc] initWithName:@TOUCH_KEYBOARD_ID "_Connection" bundleIdentifier:@TOUCH_KEYBOARD_ID];
        const OSStatus error = selectAsInputMethod();
        if (error) {
            // Without a device erhai-osk takes the system's keyboard, and launchd tries again.
            NSLog(@"not an input method: %d", (int)error);
            exit(1);
        }
    }
    [self publish];
    panels = @[[self newPanel], [self newPanel]];
    views = @[panels[0].contentView.subviews[0], panels[1].contentView.subviews[0]];
    putAboveLockScreen(panels);
    split = [NSUserDefaults.standardUserDefaults boolForKey:@"split"];

    if (desktop) {
        NSString *name = [NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleDisplayName"];
        item = [NSStatusBar.systemStatusBar statusItemWithLength:NSSquareStatusItemLength];
        item.button.image = [NSImage imageWithSystemSymbolName:@"keyboard" accessibilityDescription:name];
        item.button.toolTip = name;
        item.button.target = self;
        item.button.action = @selector(toggle);
    }

    [NSNotificationCenter.defaultCenter addObserver:self selector:@selector(screenChanged)
                                               name:NSApplicationDidChangeScreenParametersNotification object:nil];
    NSNotificationCenter *workspace = NSWorkspace.sharedWorkspace.notificationCenter;
    [workspace addObserver:self selector:@selector(letGo) name:NSWorkspaceWillSleepNotification object:nil];
    [workspace addObserver:self selector:@selector(letGo) name:NSWorkspaceSessionDidResignActiveNotification object:nil];
    [workspace addObserver:self selector:@selector(screenChanged) name:NSWorkspaceScreensDidWakeNotification object:nil];
    // AppKit holds these back from an application that is not active, and this one never is.
    [NSDistributedNotificationCenter.defaultCenter addObserver:self selector:@selector(relabel)
                                                          name:(__bridge NSString *)kTISNotifySelectedKeyboardInputSourceChanged object:nil
                                            suspensionBehavior:NSNotificationSuspensionBehaviorDeliverImmediately];
    [self relabel];
    fingers = [NSEvent addBackgroundTouchMonitorWithHandler:^{ [self touchedElsewhere:^{ return touchScreenContact(); }]; }];
    // A pen comes as a mouse, and selects where a finger scrolls: how far it goes does not matter.
    pens = [NSEvent addGlobalMonitorForEventsMatchingMask:NSEventMaskLeftMouseDown handler:^(NSEvent *event) {
        if (event.subtype != NSEventSubtypeTabletPoint) return;
        const CGPoint at = CGEventGetLocation(event.CGEvent);
        [self touchedElsewhere:^{ return (Contact){1, (NSEvent.pressedMouseButtons & 1) != 0, at.x, at.y}; }];
    }];
    if (desktop) watchScreenshotKeys(^{ [self takeScreenshot]; });
    notify_register_check([NSString stringWithFormat:@ERHAI_OSK_SEEN_FORMAT, getuid()].UTF8String, &seenToken);
    notify_register_dispatch([NSString stringWithFormat:@ERHAI_OSK_MODE_FORMAT, getuid()].UTF8String, &modeToken, dispatch_get_main_queue(), ^(int token) {
        (void)token;
        [self readMode];
    });
    [self readMode];
    return self;
}


- (NSPanel *)newPanel {
    NSPanel *panel = [[NSPanel alloc] initWithContentRect:NSZeroRect styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel
                                                  backing:NSBackingStoreBuffered defer:NO];
    panel.level = kCGAssistiveTechHighWindowLevel;
    panel.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary |
                               NSWindowCollectionBehaviorStationary | NSWindowCollectionBehaviorIgnoresCycle;
    panel.hidesOnDeactivate = NO;
    panel.canBecomeVisibleWithoutLogin = YES;
    panel.animationBehavior = NSWindowAnimationBehaviorNone;
    panel.opaque = NO;
    panel.backgroundColor = NSColor.clearColor;
    panel.contentView.wantsLayer = YES;
    [panel.contentView addSubview:[[KeyView alloc] initWithFrame:panel.contentView.bounds]];
    return panel;
}

#pragma mark Keys

- (void)publish {
    NSDictionary *properties = @{
        @kIOHIDReportDescriptorKey: [NSData dataWithBytes:kTouchDescriptor length:sizeof(kTouchDescriptor)],
        @kIOHIDProductKey: @TOUCH_KEYBOARD_PRODUCT,
        // Every login session has a keyboard, and all of them see each other's.
        @kIOHIDSerialNumberKey: @(getuid()).stringValue,
        @kIOHIDBuiltInKey: @YES,
        // IOHIDEventDriver::parseKeyboardElement takes the Globe key only from a keyboard with this property.
        @"AppleVendorSupported": @YES,
    };
    device = IOHIDUserDeviceCreateWithProperties(NULL, (__bridge CFDictionaryRef)properties, IOHIDUserDeviceOptionsCreateOnActivate);
    if (!device) {
        NSLog(@"the system refused the HID keyboard");
        exit(1);
    }
    IOHIDUserDeviceRegisterSetReportBlock(device, ^(IOHIDReportType type, uint32_t identifier, const uint8_t *report, CFIndex length) {
        (void)type, (void)identifier;
        const BOOL lit = length > 0 && report[0] & 1;
        dispatch_async(dispatch_get_main_queue(), ^{
            self->capsLock = lit;
            [self relabel];
        });
        return kIOReturnSuccess;
    });
    // Not the main queue: the system waits for the answer to a report, and the main thread may be waiting for an application.
    IOHIDUserDeviceSetDispatchQueue(device, dispatch_queue_create(TOUCH_KEYBOARD_ID, DISPATCH_QUEUE_SERIAL));
    IOHIDUserDeviceActivate(device);
}

- (void)send:(TouchReports)out {
    for (unsigned i = 0; i < out.count; ++i)
        IOHIDUserDeviceHandleReportWithTimeStamp(device, mach_absolute_time(), (const uint8_t *)&out.report[i], sizeof(TouchReport));
}

- (void)press:(unsigned)key at:(NSTimeInterval)time {
    since[key] = time;
    if (kTouchKeys[key].usage == kTouchHide) return;
    const uint8_t before = state.now.modifiers;
    [self send:touch_down(&state, key)];
    [self redraw:key from:before];
}

- (void)lift:(unsigned)key at:(NSTimeInterval)time {
    const NSTimeInterval held = time - since[key];
    // The time after which AppKit's press gesture takes a press for more than a click.
    const BOOL tapped = held < NSEvent.doubleClickInterval;
    if (kTouchKeys[key].usage == kTouchHide) {
        if (tapped) {
            erhai_osk_put(&rise, false);
        } else {
            split = !split;
            [NSUserDefaults.standardUserDefaults setBool:split forKey:@"split"];
            [self letGo];
        }
        [self settle];
        [self answer];
        return;
    }
    if (kTouchKeys[key].usage == kTouchCapsLock && held < kCapsLockHold)
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)((kCapsLockHold - held) * NSEC_PER_SEC)), dispatch_get_main_queue(),
                       ^{ [self up:key tapped:tapped]; });
    else
        [self up:key tapped:tapped];
}

- (void)up:(unsigned)key tapped:(BOOL)tapped {
    const uint8_t before = state.now.modifiers;
    [self send:touch_up(&state, key, tapped)];
    [self redraw:key from:before];
}

// As a real keyboard would: what the shortcut does stays the user's to set.
- (void)takeScreenshot {
    NSDictionary *session = CFBridgingRelease(CGSessionCopyCurrentDictionary());
    if (!session || [session[@"CGSSessionScreenIsLocked"] boolValue]) return;  // there they are erhai-osk's
    [self letGo];
    TouchReport reports[4];
    touch_shortcut(0x0a, 0x20, reports);  // left Shift and Command, and 3
    for (unsigned i = 0; i < 4; ++i)
        IOHIDUserDeviceHandleReportWithTimeStamp(device, mach_absolute_time(), (const uint8_t *)&reports[i], sizeof(TouchReport));
}

- (void)letGo {
    for (KeyView *view in views) [view forgetFingers];
    [self send:touch_release(&state)];
    [self relabel];
}

- (void)redraw:(unsigned)key from:(uint8_t)modifiers {
    if (modifiers != state.now.modifiers) {
        [self relabel];
        return;
    }
    for (KeyView *view in views) {
        const TouchRect r = touch_rect(key, view.part, (float)view.bounds.size.width, (float)view.bounds.size.height);
        [view setNeedsDisplayInRect:NSMakeRect(r.x, r.y, r.w, r.h)];
    }
}

- (void)relabel {
    const uint8_t down = state.now.modifiers;
    // Bits 1 and 5, 2 and 6: the left and right shift and option.
    legends = legendsWith((down & 0x22 ? shiftKey : 0) | (down & 0x44 ? optionKey : 0) | (capsLock ? alphaLock : 0));
    for (KeyView *view in views) view.needsDisplay = YES;
}

- (BOOL)isOn:(unsigned)key {
    return state.fingers[key] || state.now.modifiers & touch_modifier(key) || (capsLock && kTouchKeys[key].usage == kTouchCapsLock);
}

- (NSString *)legend:(unsigned)key {
    return legends[key];
}

#pragma mark Coming and going

// AppKit looks for a new text field after an event of the application's queue, and what a finger does never passes through that:
// a web page, one view with many fields, would keep the focus change to itself until the next key. An event without a meaning, the
// one a script launches a running application with, makes AppKit look. A tap ends before the press gesture takes it for more than
// a click, most of them long before that.
- (void)touchedElsewhere:(Contact (^)(void))reader {
    contact = reader;
    press = contact();
    erhai_osk_touched(&rise, press.count == 1);
    if (rise.up != shown) [self settle];
    [self answer];
    if (rise.mode != ERHAI_OSK_AUTO) return;
    under = windowAt(press);
    const unsigned finger = rise.finger;
    const NSTimeInterval last = NSEvent.doubleClickInterval + 0.1;
    for (NSNumber *after in @[@0.25, @(last)])
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(after.doubleValue * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
            const pid_t front = NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier;
            NSAppleEventDescriptor *nothing = [NSAppleEventDescriptor
                appleEventWithEventClass:kASAppleScriptSuite eventID:kASLaunchEvent
                        targetDescriptor:[NSAppleEventDescriptor descriptorWithProcessIdentifier:front]
                                returnID:kAutoGenerateReturnID transactionID:kAnyTransactionID];
            [nothing sendEventWithOptions:NSAppleEventSendNoReply | NSAppleEventSendNeverInteract timeout:0 error:nil];
            if (self->rise.finger == finger) [self look];
        });
    // Until the focus has had the time to come after the last of those events. What gets it later was not touched.
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)((last + kNextField) * NSEC_PER_SEC)), dispatch_get_main_queue(),
                   ^{ erhai_osk_unwatch(&self->rise, finger); });
}

// At what the last finger did, some time after it came down and when the focus comes to a text.
- (void)look {
    if (!rise.watched || rise.up || !rise.text) return;
    TouchKeyboardController *controller = focus;
    id<IMKTextInput> client = controller.client;
    const Contact now = contact();
    const NSRange range = client.selectedRange;
    [self findCaret:client];
    const ErhaiOskLook seen = {
        .finger = rise.finger,
        .x = press.x,
        .y = press.y,
        .stays = now.count == 1 && hypot(now.x - press.x, now.y - press.y) <= ERHAI_OSK_TAP && windowAt(press) == under,
        .lifted = !now.down,
        .inside = isWindowOf(under, client.bundleIdentifier),
        .selection = range.location != NSNotFound && range.length != 0,
        .caret = {NSMinX(caret), topOf(NSMaxY(caret)), NSWidth(caret), NSHeight(caret)},
    };
    if (erhai_osk_looked(&rise, seen, ERHAI_OSK_UNASKED)) {
        if (rise.up) [self settle];
        return;
    }
    // An application may take its time to answer.
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        const enum ErhaiOskPlace place = placeOf(seen);
        dispatch_async(dispatch_get_main_queue(), ^{
            if (self->focus != controller) return;
            erhai_osk_looked(&self->rise, seen, place);
            if (self->rise.up) [self settle];
        });
    });
}

- (void)findCaret:(id<IMKTextInput>)client {
    caret = NSZeroRect;
    [client attributesForCharacterIndex:0 lineHeightRectangle:&caret];
}

- (void)enter:(TouchKeyboardController *)controller client:(id<IMKTextInput>)client {
    // The client is still busy with the focus change it reports.
    dispatch_async(dispatch_get_main_queue(), ^{
        if (!controller.entered) return;
        // Without a field in the focus the length is INT_MAX. The Finder's icons take text too, to select a file by its name.
        const BOOL text = client.length != INT_MAX && ![client.validAttributesForMarkedText containsObject:@"__NSUsesFloatingInputWindow"];
        if (!erhai_osk_takes_focus(text, self->focus && self->focus != controller)) return;
        self->focus = controller;
        [self findCaret:client];
        [self setText:text];
    });
}

- (void)leave:(TouchKeyboardController *)controller {
    // The next client may enter before this one leaves.
    if (focus != controller) return;
    focus = nil;
    caret = NSZeroRect;
    [self setText:NO];
}

- (void)setText:(BOOL)text {
    erhai_osk_focus(&rise, text);
    if (text) {
        [self settle];  // around where the caret is now
        [self look];
        return;
    }
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(kNextField * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
        erhai_osk_left(&self->rise);
        [self settle];
    });
}

- (void)toggle {
    erhai_osk_put(&rise, !rise.up);
    [self settle];
}

- (void)readMode {
    uint64_t asked = 0;
    notify_get_state(modeToken, &asked);
    erhai_osk_set_mode(&rise, (enum ErhaiOskMode)(asked & ERHAI_OSK_MODE_BITS));
    [self screenChanged];
}

- (void)screenChanged {
    [self letGo];
    [self settle];
    // The slide up, and the lock screen's own coming.
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC), dispatch_get_main_queue(), ^{ [self answer]; });
}

// The window list is in order from the front.
- (BOOL)isBeforeLockScreen {
    for (NSDictionary *window in CFBridgingRelease(CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly, kCGNullWindowID))) {
        if ([window[(__bridge id)kCGWindowOwnerName] isEqual:@"loginwindow"]) return NO;
        if ([window[(__bridge id)kCGWindowNumber] integerValue] == panels[0].windowNumber) return YES;
    }
    return NO;
}

// To erhai-osk, which takes the system's keyboard for one that does not show.
- (void)answer {
    uint64_t asked = 0;
    notify_get_state(modeToken, &asked);
    const BOOL shows = erhai_osk_locked_mode(rise.mode) && shown && [self isBeforeLockScreen];
    const uint64_t answer = erhai_osk_answer(&rise, asked, shows);
    if (!answer) return;
    notify_set_state(seenToken, answer);
    notify_post([NSString stringWithFormat:@ERHAI_OSK_SEEN_FORMAT, getuid()].UTF8String);
}

- (void)settle {
    NSScreen *screen = builtinScreen();
    const BOOL raise = screen && rise.up;
    if (raise) {
        NSRect place = screen.frame;
        const CGFloat across = place.size.width, tall = place.size.height;
        const BOOL halves = split && across > tall;
        place.size.height = touch_height((float)(halves ? tall : across), (float)tall);
        // Not over the password, which is in the lower half. A caret may have no width, and then intersects nothing.
        atTop = erhai_osk_locked_mode(rise.mode) ||
                (!NSEqualRects(caret, NSZeroRect) && NSIntersectsRect(NSInsetRect(caret, -1, -1), place));
        if (atTop) place.origin.y = NSMaxY(screen.visibleFrame) - place.size.height;
        views[0].part = halves ? kTouchLeftHalf : kTouchWhole;
        views[1].part = kTouchRightHalf;
        if (halves) place.size.width = tall * kTouchPartQuarters[kTouchLeftHalf] / kTouchRowQuarters;
        [panels[0] setFrame:place display:YES];
        place.size.width = tall * kTouchPartQuarters[kTouchRightHalf] / kTouchRowQuarters;
        place.origin.x = NSMaxX(screen.frame) - place.size.width;
        [panels[1] setFrame:place display:YES];
        if (shown && !halves) [panels[1] orderOut:nil];
        else if (shown) [panels[1] orderFrontRegardless];
    }
    if (raise == shown) return;
    shown = raise;

    for (KeyView *view in views) {
        CALayer *layer = view.layer;
        const CGFloat height = view.frame.size.height, below = layer.superlayer.contentsAreFlipped ? height : -height;
        const CGFloat away = atTop ? -below : below;
        CABasicAnimation *slide = [CABasicAnimation animationWithKeyPath:@"transform.translation.y"];
        slide.fromValue = [layer animationForKey:@"slide"] ? [layer.presentationLayer valueForKeyPath:slide.keyPath] : @(shown ? away : 0);
        slide.toValue = @(shown ? 0 : away);
        slide.duration = NSAnimationContext.currentContext.duration;
        slide.timingFunction = [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseInEaseOut];
        slide.fillMode = kCAFillModeBoth;
        slide.removedOnCompletion = shown;
        slide.delegate = self;
        [layer addAnimation:slide forKey:@"slide"];
        // Before the slide is there, the window would show the keyboard already up.
        if (shown && (view == views[0] || views[0].part == kTouchLeftHalf)) [view.window orderFrontRegardless];
    }
}

- (void)animationDidStop:(CAAnimation *)slide finished:(BOOL)finished {
    (void)finished;
    // Only the slide down stays when it is over.
    if (slide.removedOnCompletion || shown) return;
    for (KeyView *view in views) {
        [view.window orderOut:nil];
        [view.layer removeAnimationForKey:@"slide"];
    }
    [self letGo];
}
@end

// Where the running keyboard has its keys, in points from the top left corner of the main display, for a test to touch them. The
// halves are two windows.
static int printLayout(void) {
    CGDirectDisplayID displays[8];
    uint32_t count = 0;
    CGGetActiveDisplayList(8, displays, &count);
    for (uint32_t i = 0; i < count; ++i) {
        const CGRect r = CGDisplayBounds(displays[i]);
        if (!CGDisplayIsBuiltin(displays[i])) continue;
        printf("display %g %g %g %g rotation %g\n", r.origin.x, r.origin.y, r.size.width, r.size.height,
               CGDisplayRotation(displays[i]));
    }
    NSArray *plain = legendsWith(0), *shifted = legendsWith(shiftKey);
    unsigned found = 0;
    CGRect at[2] = {CGRectZero, CGRectZero};
    for (NSDictionary *window in CFBridgingRelease(CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly, kCGNullWindowID))) {
        const pid_t owner = [window[(__bridge id)kCGWindowOwnerPID] intValue];
        if (found < 2 && [window[(__bridge id)kCGWindowLayer] intValue] == kCGAssistiveTechHighWindowLevel &&
            [[NSRunningApplication runningApplicationWithProcessIdentifier:owner].bundleIdentifier isEqual:@TOUCH_KEYBOARD_ID])
            CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)window[(__bridge id)kCGWindowBounds], &at[found++]);
    }
    for (unsigned i = 0; i < found; ++i) {
        const TouchPart part = found == 1 ? kTouchWhole : at[i].origin.x < at[1 - i].origin.x ? kTouchLeftHalf : kTouchRightHalf;
        printf("keyboard %g %g %g %g\n", at[i].origin.x, at[i].origin.y, at[i].size.width, at[i].size.height);
        for (unsigned key = 0; key < kTouchKeyCount; ++key) {
            const TouchRect r = touch_rect(key, part, (float)at[i].size.width, (float)at[i].size.height);
            if (!r.w) continue;
            printf("key %#x %.1f %.1f %s %s\n", kTouchKeys[key].usage, at[i].origin.x + r.x + r.w / 2, at[i].origin.y + r.y + r.h / 2,
                   [plain[key] UTF8String], [shifted[key] UTF8String]);
        }
    }
    if (found) return 0;
    puts("keyboard hidden");
    return 1;
}

int main(int argc, char **argv) {
    @autoreleasepool {
        if (argc == 2 && !strcmp(argv[1], "--layout")) return printLayout();
        // launchd starts it, and the text input system may have before: the second waits here, to take over when the first ends.
        NSString *lock = [NSTemporaryDirectory() stringByAppendingPathComponent:@TOUCH_KEYBOARD_ID];
        open(lock.fileSystemRepresentation, O_CREAT | O_EXLOCK | O_CLOEXEC, 0600);
        [NSApplication sharedApplication];
        keyboard = [Keyboard new];
        [NSApp run];
    }
}
