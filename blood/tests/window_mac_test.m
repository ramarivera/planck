// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// Standalone: clang -fobjc-arc -Wall -Wextra -Werror window_mac_test.m -framework AppKit
// The windows are never ordered in, and nothing takes the focus.
#import "../cmd/planck_gui/window_mac.m"
#include <stdio.h>
#include <stdlib.h>

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "line %d failed: %s\n", __LINE__, #x); exit(1); \
} } while (0)

static int fronted, restored;
@interface TestWindow : NSWindow
@property(nonatomic) BOOL down, visibly;
@end
@implementation TestWindow
- (BOOL)isMiniaturized { return _down; }
- (NSWindowOcclusionState)occlusionState { return _visibly ? NSWindowOcclusionStateVisible : 0; }
- (void)deminiaturize:(id)sender { (void)sender; _down = NO; restored++; }
- (void)makeKeyAndOrderFront:(id)sender { (void)sender; fronted++; }
@end

@interface QuietApplication : NSApplication
@end
static int activations;
@implementation QuietApplication
- (void)activateIgnoringOtherApps:(BOOL)flag { (void)flag; activations++; }
@end

static TestWindow *stream, *launcher;
void *blood_mac_nswindow(uint64_t host) {
    return (__bridge void *)(host == 9 ? stream : host == 8 ? launcher : nil);
}

static TestWindow *window(double x, double y, double w, double h) {
    TestWindow *made = [[TestWindow alloc] initWithContentRect:NSMakeRect(x, y, w, h)
        styleMask:NSWindowStyleMaskBorderless backing:NSBackingStoreBuffered defer:YES];
    made.releasedWhenClosed = NO;
    return made;
}

static void say(NSNotificationName name, NSWindow *w) {
    [NSNotificationCenter.defaultCenter postNotificationName:name object:w];
}

int main(void) {
    @autoreleasepool {
        CHECK([[QuietApplication sharedApplication] isKindOfClass:QuietApplication.class]);
        launcher = window(100, 100, 400, 300);
        stream = window(0, 0, 200, 100);
        CHECK(planck_gui_window_place(9, 8) == 1);
        CHECK(NSEqualRects(stream.frame, NSMakeRect(200, 200, 200, 100)));
        // A larger one keeps the launcher's top left corner.
        [stream setContentSize:NSMakeSize(600, 200)];
        CHECK(planck_gui_window_place(9, 8) == 1);
        CHECK(NSMinX(stream.frame) == 100 && NSMaxY(stream.frame) == 350);
        CHECK(planck_gui_window_place(9, 7) == 0 && planck_gui_window_place(7, 8) == 0);

        CHECK(planck_gui_window_raise(9, 8) == 1 && fronted == 1 && restored == 0 && activations == 1);
        stream.down = YES;
        CHECK(planck_gui_window_raise(9, 8) == 1 && fronted == 2 && restored == 1);
        CHECK(planck_gui_window_raise(7, 8) == 0 && activations == 2);

        CHECK(!planck_gui_window_moving(9));
        say(NSWindowWillEnterFullScreenNotification, stream);
        CHECK(planck_gui_window_moving(9) && !planck_gui_window_moving(8));
        say(NSWindowDidEnterFullScreenNotification, stream);
        CHECK(!planck_gui_window_moving(9));
        say(NSWindowWillExitFullScreenNotification, stream);
        CHECK(planck_gui_window_moving(9));
        say(NSWindowDidExitFullScreenNotification, launcher);
        CHECK(planck_gui_window_moving(9));
        say(NSWindowDidExitFullScreenNotification, stream);
        CHECK(!planck_gui_window_moving(9) && !planck_gui_window_moving(7));

        // Out of sight, a window waits, unless it was never seen.
        CHECK(!planck_gui_window_unshown(9) && !planck_gui_window_unshown(7));
        stream.visibly = YES;
        CHECK(!planck_gui_window_unshown(9));
        stream.visibly = NO;
        CHECK(planck_gui_window_unshown(9) && !planck_gui_window_unshown(8));
        stream.visibly = YES;
        CHECK(!planck_gui_window_unshown(9));
        puts("window: ok");
    }
    return 0;
}
