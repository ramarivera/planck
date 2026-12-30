// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
#import <AppKit/AppKit.h>

extern void *blood_mac_nswindow(uint64_t host);
static NSWindow *window_of(uint64_t host) { return (__bridge NSWindow *)blood_mac_nswindow(host); }

// The top left corner stays on the launcher, so that the window opens on its display.
int32_t planck_gui_window_place(uint64_t host, uint64_t over) {
    NSWindow *w = window_of(host), *base = window_of(over);
    if (!w || !base) return 0;
    NSRect a = w.frame, b = base.frame;
    [w setFrameTopLeftPoint:NSMakePoint(NSMinX(b) + fmax((NSWidth(b) - NSWidth(a)) / 2, 0),
                                        NSMaxY(b) - fmax((NSHeight(b) - NSHeight(a)) / 2, 0))];
    return 1;
}

int32_t planck_gui_window_raise(uint64_t host, uint64_t from) {
    (void)from;
    NSWindow *w = window_of(host);
    if (!w) return 0;
    if (w.miniaturized) [w deminiaturize:nil];
    [NSApp activateIgnoringOtherApps:YES];
    [w makeKeyAndOrderFront:nil];
    return 1;
}

// The style mask says full screen from the start of the move there, and AppKit ignores a
// second one until it ends. GUI thread only.
int32_t planck_gui_window_moving(uint64_t host) {
    static NSHashTable<NSWindow *> *moving;
    if (!moving) {
        moving = [NSHashTable weakObjectsHashTable];
        NSNotificationCenter *c = NSNotificationCenter.defaultCenter;
        for (NSNotificationName n in @[ NSWindowWillEnterFullScreenNotification, NSWindowWillExitFullScreenNotification ])
            [c addObserverForName:n object:nil queue:nil usingBlock:^(NSNotification *e) { [moving addObject:e.object]; }];
        for (NSNotificationName n in @[ NSWindowDidEnterFullScreenNotification, NSWindowDidExitFullScreenNotification ])
            [c addObserverForName:n object:nil queue:nil usingBlock:^(NSNotification *e) { [moving removeObject:e.object]; }];
    }
    NSWindow *w = window_of(host);
    return w && [moving containsObject:w];
}

// Metal hands out another drawable instead of waiting for the display.
// A window out of sight, covered or on another Space, gets its drawables back only once it is
// seen again, and until then drawing it can block this thread for a second. One that was never
// in sight may be waiting for its first frame.
int32_t planck_gui_window_unshown(uint64_t host) {
    static NSHashTable<NSWindow *> *seen;
    if (!seen) seen = [NSHashTable weakObjectsHashTable];
    NSWindow *w = window_of(host);
    if (!w) return 0;
    if (w.occlusionState & NSWindowOcclusionStateVisible) {
        [seen addObject:w];
        return 0;
    }
    return [seen containsObject:w];
}

// Sessions still run on the window's own thread here.
int32_t planck_gui_window_wake(uint64_t host) {
    (void)host;
    return 0;
}
