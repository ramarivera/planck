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
