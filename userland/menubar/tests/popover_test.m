// SPDX-License-Identifier: BSD-2-Clause-Patent
#import "StatusPopoverView.h"
#include <assert.h>

int main(void) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        ErhaiStatusPrefs prefs = { .showCpu = YES, .showPanelCompute = YES };
        ErhaiStatusPopoverController *controller = [[ErhaiStatusPopoverController alloc]
            initWithAppVersion:@"1" macOSLabel:@"macOS" commitShort:nil prefs:prefs];
        NSView *root = controller.view;
        NSView *container = root.subviews.firstObject;
        NSSize dashboard = root.frame.size;
        controller.customizeMode = YES;

        // Stand in for the origin assigned by NSPopover after the mode switch.
        [root setFrameOrigin:NSMakePoint(13, 9)];
        NSRect customize = root.frame;
        assert(!NSEqualSizes(customize.size, dashboard));
        prefs.showCpu = NO;
        [controller setPrefs:prefs];
        assert(NSEqualRects(root.frame, customize));
        assert(NSEqualRects(container.frame, root.bounds));

        controller.customizeMode = NO;
        assert(NSEqualSizes(root.frame.size, dashboard));
        assert(NSEqualPoints(root.frame.origin, customize.origin));
        assert(NSEqualRects(container.frame, root.bounds));
    }
    return 0;
}
