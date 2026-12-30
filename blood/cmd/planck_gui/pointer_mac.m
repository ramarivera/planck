// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
#import <AppKit/AppKit.h>
#import <CoreGraphics/CoreGraphics.h>
#include <string.h>
#include <math.h>

extern void *blood_mac_nswindow(uint64_t host);

// The window while the user is in it. The launcher or the stream's can have the keyboard.
static NSWindow *front_window(uint64_t host) {
    NSWindow *window = (__bridge NSWindow *)blood_mac_nswindow(host);
    return window && NSApp.active && NSApp.keyWindow == window ? window : nil;
}

// A relative hold: its monitor, its window and the motion nobody has taken yet.
static id pointer_monitor;
static __weak NSWindow *pointer_window;
static double motion_x, motion_y;

// How long after a warp its event may take, in seconds. Go's trace saw 6 to 10 ms.
static const NSTimeInterval WARP_EVENT_WAIT = 0.1;

// Warps made during a relative hold whose motion the next event still carries.
static struct {
    CGPoint by, to;
    NSTimeInterval at;
    BOOL queued;
} unwarp;

// Takes an event's motion less the warps it carries: the first event at their target, stamped at or
// after the last of them. One stamped before was queued before it and is the mouse's alone.
static void take_motion(double dx, double dy, BOOL known, CGPoint at, NSTimeInterval stamp) {
    if (unwarp.queued) {
        if (stamp <= 0) stamp = NSProcessInfo.processInfo.systemUptime;
        if (stamp - unwarp.at > WARP_EVENT_WAIT) {
            unwarp.queued = NO;
        } else if (stamp >= unwarp.at && (!known || (fabs(at.x - unwarp.to.x) <= 1 && fabs(at.y - unwarp.to.y) <= 1))) {
            dx -= unwarp.by.x;
            dy -= unwarp.by.y;
            unwarp.queued = NO;
        }
    }
    motion_x += dx;
    motion_y += dy;
}

int32_t planck_gui_pointer(uint64_t host, int32_t enable, double *dx, double *dy) {
    NSWindow *window = enable ? front_window(host) : nil;
    if (!window) {
        if (pointer_monitor) {
            [NSEvent removeMonitor:pointer_monitor];
            pointer_monitor = nil;
            unwarp.queued = NO;
            CGAssociateMouseAndMouseCursorPosition(true);
            [NSCursor unhide];
        }
        return 0;
    }
    pointer_window = window;
    if (!pointer_monitor) {
        if (CGAssociateMouseAndMouseCursorPosition(false) != kCGErrorSuccess) return 0;
        motion_x = motion_y = 0;
        unwarp.queued = NO;
        pointer_monitor = [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskMouseMoved |
            NSEventMaskLeftMouseDragged | NSEventMaskRightMouseDragged | NSEventMaskOtherMouseDragged
            handler:^NSEvent *(NSEvent *e) {
                if (e.window && e.window == pointer_window) {
                    CGEventRef cg = e.CGEvent;
                    take_motion(e.deltaX, e.deltaY, cg != NULL, cg ? CGEventGetLocation(cg) : CGPointZero, e.timestamp);
                }
                return e;
            }];
        if (!pointer_monitor) { CGAssociateMouseAndMouseCursorPosition(true); return 0; }
        [NSCursor hide];
    }
    *dx = motion_x; *dy = motion_y;
    motion_x = motion_y = 0;
    return 1;
}

#import <IOKit/hidsystem/IOLLEvent.h>
#import <os/lock.h>
static os_unfair_lock edge_mu = OS_UNFAIR_LOCK_INIT;
#define EDGE_LOCK() os_unfair_lock_lock(&edge_mu)
#define EDGE_UNLOCK() os_unfair_lock_unlock(&edge_mu)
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
static uint64_t key_host;
extern float blood_ui_ui_scale(uint64_t host);

// The toolkit drops the buttons past the left and every drag but the left's.
static BOOL mouse_edge(NSEvent *e) {
    BOOL right = e.type == NSEventTypeRightMouseDown || e.type == NSEventTypeRightMouseDragged || e.type == NSEventTypeRightMouseUp;
    BOOL down = e.type == NSEventTypeRightMouseDown || e.type == NSEventTypeOtherMouseDown;
    BOOL drag = e.type == NSEventTypeRightMouseDragged || e.type == NSEventTypeOtherMouseDragged;
    if (!right && !down && !drag && e.type != NSEventTypeOtherMouseUp) return NO;
    // AppKit calls some right buttons 0.
    NSInteger n = right ? 1 : e.buttonNumber;
    if (n < 1 || n > 4) return YES;
    // The toolkit's view is flipped, so its y runs down as the scene's does.
    NSView *view = key_owner.contentView;
    NSPoint p = [view convertPoint:e.locationInWindow fromView:nil];
    if (!view.flipped) p.y = NSHeight(view.bounds) - p.y;
    float ui = blood_ui_ui_scale(key_host);
    double unit = 16 / (ui > 0 ? ui : 1);
    button_edge(drag ? 0 : (uint32_t)n + 1, down || drag, (int32_t)lround(p.x * unit), (int32_t)lround(p.y * unit));
    return YES;
}

static void observe_edge(NSEvent *e) {
    if (!key_owner || !NSApp.active || NSApp.keyWindow != key_owner ||
        (e.window != key_owner && !(e.type == NSEventTypeFlagsChanged && !e.window)) || mouse_edge(e)) return;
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
}

// Settings records a chord. A press it takes goes no further, or Cmd+Q would quit from the menu.
static BOOL recording;

static BOOL recorded(NSEvent *e) {
    return recording && key_owner && e.type == NSEventTypeKeyDown && e.window == key_owner && NSApp.keyWindow == key_owner;
}

@interface PlanckApplication : NSApplication
@end
@implementation PlanckApplication
- (NSEvent *)nextEventMatchingMask:(NSEventMask)mask untilDate:(NSDate *)until
                           inMode:(NSRunLoopMode)mode dequeue:(BOOL)dequeue {
    for (;;) {
        NSEvent *e = [super nextEventMatchingMask:mask untilDate:until inMode:mode dequeue:dequeue];
        if (!dequeue || !e) return e;
        observe_edge(e);
        if (!recorded(e)) return e;
    }
}
@end

int32_t planck_gui_keys_enable(uint64_t host, int32_t mode) {
    if (mode < 0) return [[PlanckApplication sharedApplication] isKindOfClass:PlanckApplication.class];
    // A right click doesn't bring a window to the front here, so mode 2 has nothing to hear.
    // Mode 3 is mode 1 for Settings recording a chord.
    BOOL keys = mode == 1 || mode == 3;
    NSWindow *next = keys ? front_window(host) : nil;
    recording = mode == 3 && next;
    if (key_owner != next || !next) drop_edges();
    key_owner = next;
    key_host = host;
    edge_mode = next ? 1 : 0;
    return !keys || next != nil;
}

// The buttons down now, as 1 << planck.input.Button.
int32_t planck_gui_buttons_down(uint64_t host) {
    (void)host;
    return (int32_t)((NSEvent.pressedMouseButtons & 0x1f) << 1);
}

static CGFloat cursor_scale(NSWindow *window) {
    CGFloat scale = window.backingScaleFactor;
    return scale > 0 ? scale : 1;
}

uint32_t planck_gui_cursor_dpi(uint64_t host) {
    return (uint32_t)(96 * cursor_scale((__bridge NSWindow *)blood_mac_nswindow(host)) + 0.5);
}

// GUI thread only. ARC owns the current shape until replacement or reset.
static NSCursor *stream_cursor;
static int32_t stream_mode;
static uint64_t stream_revision;

static void reset_stream_cursor(void) {
    if (stream_cursor && NSCursor.currentCursor == stream_cursor)
        [NSCursor.arrowCursor set];
    stream_cursor = nil;
    stream_mode = 0;
    stream_revision = 0;
}

static NSCursor *make_stream_cursor(uint32_t width, uint32_t height,
                                    uint32_t hot_x, uint32_t hot_y,
                                    const uint8_t *bgra, CGFloat scale) {
    // AppKit owns the planes. Preserve row order and premultiplied alpha.
    NSBitmapImageRep *rep = [[NSBitmapImageRep alloc]
        initWithBitmapDataPlanes:NULL pixelsWide:width pixelsHigh:height
        bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO
        colorSpaceName:NSDeviceRGBColorSpace
        bitmapFormat:NSBitmapFormatAlphaFirst | NSBitmapFormatThirtyTwoBitLittleEndian
        bytesPerRow:4 * width bitsPerPixel:32];
    if (!rep.bitmapData) return nil;
    memcpy(rep.bitmapData, bgra, 4 * width * height);

    NSSize size = NSMakeSize(width / scale, height / scale);
    rep.size = size;
    NSImage *image = [[NSImage alloc] initWithSize:size];
    if (!image) return nil;
    [image addRepresentation:rep];
    NSPoint hot = NSMakePoint(hot_x / scale, hot_y / scale);
    return [[NSCursor alloc] initWithImage:image hotSpot:hot];
}

int32_t planck_gui_cursor(uint64_t host, int32_t mode, uint64_t revision,
                          uint32_t width, uint32_t height, uint32_t hot_x, uint32_t hot_y,
                          const uint8_t *bgra, uint64_t count) {
    if (mode == 0) {
        reset_stream_cursor();
        return 1;
    }

    NSWindow *window = front_window(host);
    NSView *view = window.contentView;
    if (!view || (mode != 1 && mode != 2) ||
        (mode == 2 && (!bgra || !width || width > 512 || !height || height > 512 ||
                       count != 4 * width * height || hot_x >= width || hot_y >= height))) {
        reset_stream_cursor();
        return 0;
    }
    NSPoint p = [view convertPoint:window.mouseLocationOutsideOfEventStream fromView:nil];
    if (![view mouse:p inRect:view.visibleRect]) {
        reset_stream_cursor();
        return 0;
    }

    if (mode != stream_mode || revision != stream_revision) {
        // A transparent cursor leaves raw capture's hide/unhide balance untouched.
        static const uint8_t clear[4] = {0};
        NSCursor *next = mode == 1
            ? make_stream_cursor(1, 1, 0, 0, clear, 1)
            : make_stream_cursor(width, height, hot_x, hot_y, bgra, cursor_scale(window));
        if (!next) {
            reset_stream_cursor();
            return 0;
        }
        stream_cursor = next;
        stream_mode = mode;
        stream_revision = revision;
    }
    // AppKit can replace our cursor during event dispatch on the same revision.
    if (NSCursor.currentCursor != stream_cursor) [stream_cursor set];
    return 1;
}

// Where a rectangle of the scene is on the screen, as Quartz counts it: from the primary screen's top left.
static BOOL on_screen(NSWindow *window, double vw, double vh, double x, double y, double w, double h, CGRect *out) {
    NSView *view = window.contentView;
    NSScreen *primary = NSScreen.screens.firstObject;
    if (!view || !primary || !(vw > 0 && vh > 0)) return NO;
    NSRect content = [window convertRectToScreen:[view convertRect:view.bounds toView:nil]];
    if (NSIsEmptyRect(content)) return NO;
    CGFloat sx = NSWidth(content) / vw, sy = NSHeight(content) / vh;
    *out = CGRectMake(NSMinX(content) + x * sx, NSMaxY(primary.frame) - NSMaxY(content) + y * sy, w * sx, h * sy);
    return YES;
}

// Quartz warps don't generate motion. Route the new point through this window's event queue so
// overlay hit testing and a held drag still work when the user stops moving there.
static BOOL tell_moved(NSWindow *window, CGPoint to) {
    NSPoint screen = NSMakePoint(to.x, NSMaxY(NSScreen.screens.firstObject.frame) - to.y);
    NSEventType type = (NSEvent.pressedMouseButtons & 1) ? NSEventTypeLeftMouseDragged : NSEventTypeMouseMoved;
    NSEvent *event = [NSEvent mouseEventWithType:type
        location:[window convertPointFromScreen:screen]
        modifierFlags:NSEvent.modifierFlags timestamp:NSProcessInfo.processInfo.systemUptime
        windowNumber:window.windowNumber context:nil eventNumber:0 clickCount:0 pressure:0];
    if (!event) return NO;
    [NSApp postEvent:event atStart:NO];
    return YES;
}

int32_t planck_gui_pointer_place(uint64_t host, double vw, double vh, double x, double y) {
    NSWindow *window = front_window(host);
    CGRect all, at;
    if (!window || !(x >= 0 && y >= 0 && x <= vw && y <= vh) ||
        !on_screen(window, vw, vh, 0, 0, vw, vh, &all) || !on_screen(window, vw, vh, x, y, 0, 0, &at)) return 0;
    // The picture's far edge is one past its last point.
    CGPoint to = CGPointMake(fmin(at.origin.x, CGRectGetMaxX(all) - 1), fmin(at.origin.y, CGRectGetMaxY(all) - 1));
    CGEventRef now = CGEventCreate(NULL);
    if (!now) return 0;
    CGPoint from = CGEventGetLocation(now);
    CFRelease(now);
    NSTimeInterval when = NSProcessInfo.processInfo.systemUptime;
    if (CGWarpMouseCursorPosition(to) != kCGErrorSuccess) return 0;
    if (pointer_monitor) {
        CGPoint by = unwarp.queued ? unwarp.by : CGPointZero;
        unwarp.by = CGPointMake(by.x + to.x - from.x, by.y + to.y - from.y);
        unwarp.to = to;
        unwarp.at = when;
        unwarp.queued = YES;
        return 1;
    }
    // Quartz holds the mouse still for a moment after a warp unless it is told not to.
    if (CGAssociateMouseAndMouseCursorPosition(true) != kCGErrorSuccess) return 0;
    return tell_moved(window, to);
}

// AppKit has no ClipCursor. Like the Go viewer, keep the cursor associated
// and correct escapes in screen points. Polling also catches motion outside
// the key window where a local NSEvent monitor receives no mouse movement.
int32_t planck_gui_confine(uint64_t host, int32_t enable, double vw, double vh,
                           double x, double y, double w, double h) {
    if (!enable || !NSApp.active) return 0;
    NSWindow *window = (__bridge NSWindow *)blood_mac_nswindow(host);
    if (!window || window != NSApp.keyWindow) return 0;
    NSView *view = window.contentView;
    if (!view || !window.visible || window.miniaturized ||
        window.inLiveResize || !(vw > 0 && vh > 0 && w > 0 && h > 0)) return 0;
    CGRect area;
    if (!on_screen(window, vw, vh, x, y, w, h, &area)) return 0;
    NSPoint pos = NSEvent.mouseLocation;
    CGFloat py = NSMaxY(NSScreen.screens.firstObject.frame) - pos.y;
    CGPoint target = CGPointMake(fmax(area.origin.x, fmin(pos.x, CGRectGetMaxX(area) - 1)),
                                 fmax(area.origin.y, fmin(py, CGRectGetMaxY(area) - 1)));
    if (target.x == pos.x && target.y == py) return 1;
    CGError moved = CGWarpMouseCursorPosition(target);
    CGError associated = CGAssociateMouseAndMouseCursorPosition(true);
    if (moved != kCGErrorSuccess || associated != kCGErrorSuccess) return 0;
    return tell_moved(window, target);
}

#import "syskeys_mac.h"
#import "drop_mac.h"
