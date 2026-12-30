// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
#import <AppKit/AppKit.h>

extern void *blood_mac_nswindow(uint64_t host);

int32_t planck_gui_window_fullscreen(uint64_t host) {
    NSWindow *window = (__bridge NSWindow *)blood_mac_nswindow(host);
    if (!window) return -1;
    return (window.styleMask & NSWindowStyleMaskFullScreen) != 0;
}

// NSApp's presentation options. next below 0 only reads them. AppKit raises on
// a mix it doesn't take, which DockGuard never asks for.
int64_t planck_gui_presentation(int64_t next) {
    if (next >= 0) NSApp.presentationOptions = (NSApplicationPresentationOptions)next;
    return (int64_t)NSApp.presentationOptions;
}
