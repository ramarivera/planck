// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
#import <AppKit/AppKit.h>
#import <QuartzCore/CAMetalLayer.h>

extern void *blood_mac_nswindow(uint64_t host);

// The toolkit's layers wait for the display by default. Go's surface turns
// that off for a stream (gpusurface_darwin.go, setDisplaySyncEnabled).
int32_t planck_gui_present_now(uint64_t host, int32_t now) {
    NSWindow *window = (__bridge NSWindow *)blood_mac_nswindow(host);
    int32_t changed = 0;
    for (NSView *view in window.contentView.subviews) {
        if (![view.layer isKindOfClass:[CAMetalLayer class]]) continue;
        ((CAMetalLayer *)view.layer).displaySyncEnabled = now == 0;
        changed = 1;
    }
    return now && changed;
}
