// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
#import <AppKit/AppKit.h>
#import <CoreGraphics/CoreGraphics.h>

int32_t planck_gui_pointer(uint64_t host, int32_t enable, double *dx, double *dy) {
    static id monitor;
    static double x, y;
    (void)host;
    if (!enable || !NSApp.active || !NSApp.keyWindow) {
        if (monitor) {
            [NSEvent removeMonitor:monitor];
            monitor = nil;
            CGAssociateMouseAndMouseCursorPosition(true);
            [NSCursor unhide];
        }
        return 0;
    }
    if (!monitor) {
        if (CGAssociateMouseAndMouseCursorPosition(false) != kCGErrorSuccess) return 0;
        x = y = 0;
        monitor = [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskMouseMoved |
            NSEventMaskLeftMouseDragged | NSEventMaskRightMouseDragged | NSEventMaskOtherMouseDragged
            handler:^NSEvent *(NSEvent *e) {
                if (e.window == NSApp.keyWindow) { x += e.deltaX; y += e.deltaY; }
                return e;
            }];
        if (!monitor) { CGAssociateMouseAndMouseCursorPosition(true); return 0; }
        [NSCursor hide];
    }
    *dx = x; *dy = y;
    x = y = 0;
    return 1;
}

#import <IOKit/hidsystem/IOLLEvent.h>
#import "window_keys.h"
#import <mach/mach_time.h>

static uint64_t edge_time_ns(void) {
    mach_timebase_info_data_t tb;
    if (mach_timebase_info(&tb) != KERN_SUCCESS || !tb.denom) return 0;
    return (uint64_t)((__uint128_t)mach_absolute_time() * tb.numer / tb.denom);
}

// Blood consumes key events directly in nextEventMatchingMask:, before
// sendEvent: or a local NSEvent monitor would see them. Observe only events
// dequeued for Planck's active key window during a streaming poll.
static __weak NSWindow *key_owner;
@interface PlanckApplication : NSApplication
@end
@implementation PlanckApplication
- (NSEvent *)nextEventMatchingMask:(NSEventMask)mask untilDate:(NSDate *)until
                           inMode:(NSRunLoopMode)mode dequeue:(BOOL)dequeue {
    NSEvent *e = [super nextEventMatchingMask:mask untilDate:until inMode:mode dequeue:dequeue];
    if (!dequeue || !e || !key_owner || !self.active || self.keyWindow != key_owner ||
        (e.window != key_owner && !(e.type == NSEventTypeFlagsChanged && !e.window))) return e;
    if (e.type == NSEventTypeKeyDown || e.type == NSEventTypeKeyUp) {
        if (e.type == NSEventTypeKeyUp || !e.isARepeat) window_edge(e.keyCode, e.type == NSEventTypeKeyDown);
    } else if (e.type == NSEventTypeFlagsChanged) {
        static const NSUInteger bits[] = {
            NX_DEVICERCMDKEYMASK, NX_DEVICELCMDKEYMASK, NX_DEVICELSHIFTKEYMASK, 0,
            NX_DEVICELALTKEYMASK, NX_DEVICELCTLKEYMASK, NX_DEVICERSHIFTKEYMASK,
            NX_DEVICERALTKEYMASK, NX_DEVICERCTLKEYMASK
        };
        if (e.keyCode == 0x39) {
            window_edge(e.keyCode, 1);
            window_edge(e.keyCode, 0);
        } else if (e.keyCode >= 0x36 && e.keyCode <= 0x3e) {
            window_edge(e.keyCode, (e.modifierFlags & bits[e.keyCode - 0x36]) != 0);
        }
    }
    return e;
}
@end

int32_t planck_gui_keys_enable(int32_t enable) {
    if (enable < 0) return [[PlanckApplication sharedApplication] isKindOfClass:PlanckApplication.class];
    NSWindow *next = enable && NSApp.active ? NSApp.keyWindow : nil;
    if (key_owner != next || !next) edge_count = 0;
    key_owner = next;
    return !enable || next != nil;
}
