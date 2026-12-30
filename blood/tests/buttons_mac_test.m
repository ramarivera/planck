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
static NSWindow *viewer, *launcher, *in_front;
float blood_ui_ui_scale(uint64_t host) { CHECK(host == 9); return ui_scale; }
void *blood_mac_nswindow(uint64_t host) { return host == 9 ? (__bridge void *)viewer : NULL; }
int32_t planck_gui_window_wake(uint64_t host) { (void)host; return 1; }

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
- (NSWindow *)keyWindow { return in_front ?: viewer; }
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

// Cmd+Q as a menu bar has it.
@interface Quitter : NSObject
@property(nonatomic) int quits;
@end
@implementation Quitter
- (void)quit:(id)sender { (void)sender; _quits++; }
@end

static NSEvent *key(NSEventType kind, NSString *text, unsigned short code, NSEventModifierFlags mods) {
    return [NSEvent keyEventWithType:kind location:NSZeroPoint modifierFlags:mods timestamp:0
        windowNumber:viewer.windowNumber context:nil characters:text charactersIgnoringModifiers:text isARepeat:NO keyCode:code];
}

// Hands everything queued to the app as the toolkit does, menu first. Returns the presses it saw.
static int pump(void) {
    int seen = 0;
    NSEvent *e;
    while ((e = [NSApp nextEventMatchingMask:NSEventMaskKeyDown | NSEventMaskKeyUp untilDate:NSDate.distantPast
            inMode:NSDefaultRunLoopMode dequeue:YES])) {
        if (e.type != NSEventTypeKeyDown) continue;
        seen++;
        [NSApp.mainMenu performKeyEquivalent:e];
    }
    return seen;
}

// The jump of a warp comes with the next event at its target. The mouse's own motion stays.
static void test_warped_motion(void) {
    CGPoint to = {500, 300}, away = {120, 80};
    unwarp.by = CGPointMake(400, -50);
    unwarp.to = to;
    unwarp.at = 10;
    unwarp.queued = YES;
    motion_x = motion_y = 0;
    take_motion(3, 4, YES, to, 9.99);
    CHECK(motion_x == 3 && motion_y == 4 && unwarp.queued);
    take_motion(1, 1, YES, away, 10.004);
    CHECK(motion_x == 4 && motion_y == 5 && unwarp.queued);
    take_motion(402, -49, YES, to, 10.008);
    CHECK(motion_x == 6 && motion_y == 6 && !unwarp.queued);
    take_motion(5, 0, YES, to, 10.01);
    CHECK(motion_x == 11 && motion_y == 6);
    unwarp.queued = YES;
    take_motion(1, 0, YES, to, 10.2);
    CHECK(motion_x == 12 && !unwarp.queued);
    motion_x = motion_y = 0;
    puts("macOS warped motion passed: queued before, elsewhere, carried, late");
}

static void test_recording(void) {
    Quitter *quitter = [Quitter new];
    NSMenu *bar = [NSMenu new], *menu = [NSMenu new];
    NSMenuItem *item = [bar addItemWithTitle:@"App" action:nil keyEquivalent:@""];
    [menu addItemWithTitle:@"Quit" action:@selector(quit:) keyEquivalent:@"q"].target = quitter;
    item.submenu = menu;
    NSApp.mainMenu = bar;
    const uint32_t q = 12;
    for (int mode = 1; mode <= 3; mode += 2) {
        CHECK(planck_gui_keys_enable(9, mode) == 1);
        [NSApp postEvent:key(NSEventTypeKeyDown, @"q", q, NSEventModifierFlagCommand) atStart:NO];
        [NSApp postEvent:key(NSEventTypeKeyUp, @"q", q, NSEventModifierFlagCommand) atStart:NO];
        // The app hears both edges either way. Only outside a recording does the menu act.
        CHECK(pump() == (mode == 1) && quitter.quits == 1);
        CHECK(next() == q && next() == (q | EDGE_UP) && !next());
    }
    CHECK(planck_gui_keys_enable(9, 1) == 1);
    [NSApp postEvent:key(NSEventTypeKeyDown, @"q", q, NSEventModifierFlagCommand) atStart:NO];
    CHECK(pump() == 1 && quitter.quits == 2 && next() == q);
    CHECK(planck_gui_keys_enable(9, 0) == 1);
    puts("macOS recording passed: Cmd+Q is heard and doesn't quit, and quits again afterwards");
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
        // With the launcher in front, none of its keys or clicks are the stream's.
        launcher = in_front = [NSWindow new];
        CHECK(planck_gui_keys_enable(9, 1) == 0);
        mouse(NSEventTypeRightMouseDown, 1, 10, 20);
        CHECK(!next());
        double dx, dy;
        CHECK(planck_gui_pointer_place(9, 200, 100, 1, 1) == 0);
        CHECK(planck_gui_pointer(9, 1, &dx, &dy) == 0 && planck_gui_cursor(9, 1, 1, 0, 0, 0, 0, NULL, 0) == 0);
        in_front = nil;
        CHECK(planck_gui_keys_enable(9, 1) == 1);
        CHECK(planck_gui_keys_enable(9, 2) == 1 && !next());
        CHECK(planck_gui_keys_enable(9, 0) == 1);
        mouse(NSEventTypeRightMouseDown, 1, 20, 90);
        CHECK(!next());
        CHECK((planck_gui_buttons_down(9) & ~0x3e) == 0);
        test_recording();
        test_warped_motion();
        puts("macOS buttons passed: pairs, drags, scale, other windows, real event, off");
    }
    return 0;
}
