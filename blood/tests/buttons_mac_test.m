// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// Standalone: clang -fobjc-arc -Wall -Wextra -Werror buttons_mac_test.m -framework AppKit
//   -framework CoreGraphics -framework QuartzCore
// Synthetic events in this process alone. The window is never ordered in.
#import "../cmd/planck_gui/pointer_mac.m"
#include <stdio.h>
#include <stdlib.h>

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "line %d failed: %s\n", __LINE__, #x); exit(1); \
} } while (0)

static float ui_scale = 1;
static NSWindow *viewer;
float blood_ui_ui_scale(uint64_t host) { CHECK(host == 9); return ui_scale; }
void *blood_mac_nswindow(uint64_t host) { return host == 9 ? (__bridge void *)viewer : NULL; }

@interface FlippedView : NSView
@end
@implementation FlippedView
- (BOOL)isFlipped { return YES; }
@end

// An app in front with the viewer as its key window, without being either.
@interface FrontApplication : PlanckApplication
@end
@implementation FrontApplication
- (BOOL)isActive { return YES; }
- (NSWindow *)keyWindow { return viewer; }
@end

// A real event of this kind for the viewer. AppKit takes the button number
// only from a CGEvent, which has no window.
@interface MouseEvent : NSEvent
@property(nonatomic) NSEventType kind;
@property(nonatomic) NSInteger number;
@property(nonatomic) NSPoint place;
@property(nonatomic) BOOL elsewhere;
@end
@implementation MouseEvent
- (NSEventType)type { return _kind; }
- (NSInteger)buttonNumber { return _number; }
- (NSPoint)locationInWindow { return _place; }
- (NSWindow *)window { return _elsewhere ? nil : viewer; }
@end

static void mouse(NSEventType kind, NSInteger number, double x, double y) {
    MouseEvent *e = [MouseEvent new];
    e.kind = kind;
    e.number = number;
    e.place = NSMakePoint(x, y);
    observe_edge(e);
}

static int32_t at_x, at_y;
static uint32_t next(void) {
    uint32_t code;
    return planck_gui_keys_read(UINT64_MAX, &code, &at_x, &at_y) == 1 ? code : 0;
}

int main(void) {
    @autoreleasepool {
        [FrontApplication sharedApplication];
        CHECK(planck_gui_keys_enable(0, -1) == 1);
        viewer = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 200, 100)
            styleMask:NSWindowStyleMaskBorderless backing:NSBackingStoreBuffered defer:NO];
        viewer.releasedWhenClosed = NO;
        viewer.contentView = [[FlippedView alloc] initWithFrame:NSMakeRect(0, 0, 200, 100)];
        mouse(NSEventTypeRightMouseDown, 1, 20, 90);
        CHECK(!next());
        CHECK(planck_gui_keys_enable(9, 1) == 1);

        for (NSInteger n = 1; n < 5; n++) {
            BOOL right = n == 1;
            uint32_t button = (uint32_t)n + 1;
            mouse(right ? NSEventTypeRightMouseDown : NSEventTypeOtherMouseDown, n, 20, 90);
            // Drags the toolkit drops.
            mouse(right ? NSEventTypeRightMouseDragged : NSEventTypeOtherMouseDragged, n, 30, 80);
            mouse(right ? NSEventTypeRightMouseDragged : NSEventTypeOtherMouseDragged, n, 50, 60);
            mouse(right ? NSEventTypeRightMouseUp : NSEventTypeOtherMouseUp, n, -1, 101);
            CHECK(next() == (EDGE_BUTTON | button) && at_x == 320 && at_y == 160);
            CHECK(next() == EDGE_BUTTON && at_x == 480 && at_y == 320);
            CHECK(next() == EDGE_BUTTON && at_x == 800 && at_y == 640);
            CHECK(next() == (EDGE_BUTTON | EDGE_UP | button) && at_x == -16 && at_y == -16);
            CHECK(!next());
        }
        // The GUI falls behind a long drag. It ends where the pointer is, after a scroll seen since.
        mouse(NSEventTypeRightMouseDown, 1, 0, 100);
        for (int i = 0; i < 1000; i++) mouse(NSEventTypeRightMouseDragged, 1, i / 10.0, 100);
        uint64_t scrolled = edge_time_ns();
        mouse(NSEventTypeRightMouseDragged, 1, 150, 100);
        uint32_t code;
        int count = 0;
        while (planck_gui_keys_read(scrolled, &code, &at_x, &at_y) == 1) count++;
        CHECK(count > 100 && count < 256 && at_x < 150 * 16);
        CHECK(next() == EDGE_BUTTON && at_x == 150 * 16 && !next());

        // The left button is the toolkit's, and a sixth has no place on the host.
        mouse(NSEventTypeLeftMouseDown, 0, 20, 90);
        mouse(NSEventTypeOtherMouseDown, 5, 20, 90);
        mouse(NSEventTypeScrollWheel, 0, 20, 90);
        CHECK(!next());
        ui_scale = 1.25f;
        mouse(NSEventTypeRightMouseDown, 1, 100, 50);
        CHECK(next() == (EDGE_BUTTON | 2) && at_x == 1280 && at_y == 640);
        ui_scale = 1;

        MouseEvent *other = [MouseEvent new];
        other.kind = NSEventTypeRightMouseDown;
        other.number = 1;
        other.elsewhere = YES;
        observe_edge(other);
        CHECK(!next());

        // A real right click through the app's own queue, the way the toolkit takes it.
        NSEvent *real = [NSEvent mouseEventWithType:NSEventTypeRightMouseDown location:NSMakePoint(10, 10)
            modifierFlags:0 timestamp:0 windowNumber:viewer.windowNumber context:nil eventNumber:0
            clickCount:1 pressure:1];
        CHECK(real.window == viewer);
        [NSApp postEvent:real atStart:YES];
        NSEvent *got = [NSApp nextEventMatchingMask:NSEventMaskRightMouseDown untilDate:NSDate.distantPast
            inMode:NSDefaultRunLoopMode dequeue:YES];
        CHECK(got.type == NSEventTypeRightMouseDown);
        CHECK(next() == (EDGE_BUTTON | 2) && at_x == 160 && at_y == 1440 && !next());

        mouse(NSEventTypeRightMouseDown, 1, 20, 90);
        CHECK(planck_gui_keys_enable(9, 2) == 1 && !next());
        CHECK(planck_gui_keys_enable(9, 0) == 1);
        mouse(NSEventTypeRightMouseDown, 1, 20, 90);
        CHECK(!next());
        CHECK((planck_gui_buttons_down(9) & ~0x3e) == 0);
        puts("macOS buttons passed: pairs, drags, scale, other windows, real event, off");
    }
    return 0;
}
