// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// Standalone: clang -fobjc-arc -Wall -Wextra -Werror syskeys_mac_test.m -framework AppKit
//   -framework ApplicationServices -framework Carbon -framework CoreGraphics -framework QuartzCore
// Synthetic events to the tap's own callback. No tap is installed and no event is posted.
#import "../cmd/planck_gui/pointer_mac.m"
#include <stdio.h>
#include <stdlib.h>

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "line %d failed: %s\n", __LINE__, #x); exit(1); \
} } while (0)

float blood_ui_ui_scale(uint64_t host) { (void)host; return 1; }
void *blood_mac_nswindow(uint64_t host) { (void)host; return NULL; }
static atomic_int woken;
int32_t planck_gui_window_wake(uint64_t host) { (void)host; atomic_fetch_add(&woken, 1); return 1; }

// Whether the system gets the event.
static bool press(CGEventType type, CGKeyCode code, CGEventFlags flags, int64_t marker) {
    CGEventRef e = CGEventCreateKeyboardEvent(NULL, code, type == kCGEventKeyDown);
    CGEventSetType(e, type);
    CGEventSetFlags(e, flags);
    CGEventSetIntegerValueField(e, kCGEventSourceUserData, marker);
    bool system = tap_event(NULL, type, e, NULL) == e;
    CFRelease(e);
    return system;
}

static uint32_t next(void) {
    uint32_t code;
    int32_t x, y;
    return planck_gui_keys_read(UINT64_MAX, &code, &x, &y) == 1 ? code : 0;
}

int main(void) {
    enum { TAB = 0x2b, G = 0x0a, CAPS = 0x39, CMD = 0xe3, RCMD = 0xe7, OPT = 0xe2 };
    const CGEventFlags cmd = kCGEventFlagMaskCommand, left = NX_DEVICELCMDKEYMASK, right = NX_DEVICERCMDKEYMASK;
    uint8_t usages[128] = {0};
    usages[0x30] = TAB; usages[0x05] = G; usages[0x39] = CAPS; usages[0x37] = CMD; usages[0x36] = RCMD; usages[0x3a] = OPT;
    const uint8_t chords[] = {0, SYS_CTRL | SYS_ALT, G, 0, SYS_META, G, 0, SYS_CTRL, 0x10, 2, SYS_CTRL, CAPS};
    planck_gui_system_keys_setup(usages, sizeof usages, chords, sizeof chords);
    static const bool none[256];

    CHECK(press(kCGEventKeyDown, 0x30, cmd, 0) && !next());
    sys_begin(none);
    // Cmd+Tab, and both Cmd keys apart.
    CHECK(!press(kCGEventFlagsChanged, 0x37, cmd | left, 0) && next() == (EDGE_SYSTEM | CMD));
    CHECK(!press(kCGEventKeyDown, 0x30, cmd | left, 0) && next() == (EDGE_SYSTEM | TAB));
    CHECK(!press(kCGEventKeyDown, 0x30, cmd | left, 0) && !next());
    CHECK(!press(kCGEventKeyUp, 0x30, cmd | left, 0) && next() == (EDGE_SYSTEM | EDGE_UP | TAB));
    CHECK(!press(kCGEventFlagsChanged, 0x36, cmd | left | right, 0) && next() == (EDGE_SYSTEM | RCMD));
    CHECK(!press(kCGEventFlagsChanged, 0x37, cmd | right, 0) && next() == (EDGE_SYSTEM | EDGE_UP | CMD));
    CHECK(press(kCGEventKeyDown, 0x05, cmd | right, 0) && press(kCGEventKeyUp, 0x05, cmd | right, 0) && !next());
    CHECK(!press(kCGEventFlagsChanged, 0x36, 0, 0) && next() == (EDGE_SYSTEM | EDGE_UP | RCMD));
    // A keyboard that doesn't tell left from right.
    CHECK(!press(kCGEventFlagsChanged, 0x37, cmd, 0) && next() == (EDGE_SYSTEM | CMD));
    CHECK(!press(kCGEventFlagsChanged, 0x37, 0, 0) && next() == (EDGE_SYSTEM | EDGE_UP | CMD));
    // Option goes to both. Caps Lock is a press and a release each time.
    CHECK(press(kCGEventFlagsChanged, 0x3a, kCGEventFlagMaskAlternate | NX_DEVICELALTKEYMASK, 0) && next() == (EDGE_SYSTEM | OPT));
    CHECK(press(kCGEventFlagsChanged, 0x3a, 0, 0) && next());
    for (int i = 0; i < 2; i++) {
        CHECK(!press(kCGEventFlagsChanged, 0x39, i ? 0 : kCGEventFlagMaskAlphaShift, 0));
        CHECK(next() == (EDGE_SYSTEM | CAPS) && next() == (EDGE_SYSTEM | EDGE_UP | CAPS) && !next());
    }
    // Planck's own chord, a host's injected key and a key without a place on the host.
    const CGEventFlags chord = kCGEventFlagMaskControl | kCGEventFlagMaskAlternate;
    CHECK(press(kCGEventKeyDown, 0x05, chord, 0) && press(kCGEventKeyUp, 0x05, chord, 0) && !next());
    CHECK(press(kCGEventKeyDown, 0x30, cmd, INJECT_MARKER) && press(kCGEventKeyDown, 0x7e, cmd, 0) && !next());
    CHECK(tap_event(NULL, kCGEventTapDisabledByTimeout, NULL, NULL) == NULL);
    // The active layout, read from macOS. Then one that types M where Tab is.
    CHECK(planck_gui_key_layout(9, 0x24) == 0 && planck_gui_key_layout(9, 500) == 0);
    int letters = 0;
    for (uint32_t code = 0; code < 128; code++) {
        int32_t typed = planck_gui_key_layout(9, code);
        letters += typed >= 0x04 && typed <= 0x1d;
    }
    printf("The active layout types %d letters\n", letters);
    layout_usages[0x30] = 0x10;
    CHECK(press(kCGEventKeyDown, 0x30, kCGEventFlagMaskControl, 0) && press(kCGEventKeyUp, 0x30, 0, 0) && !next());
    // A hosting shortcut.
    CHECK(!press(kCGEventFlagsChanged, 0x39, kCGEventFlagMaskControl, 0) && next() == (EDGE_SYSTEM | EDGE_HOTKEY | 1) && !next());
    // The GUI hangs, comes back and stops.
    CHECK(!press(kCGEventKeyDown, 0x30, 0, 0) && next());
    sys.alive_ns -= SYS_HANG_NS + 1;
    CHECK(press(kCGEventKeyUp, 0x30, 0, 0));
    CHECK(sys_alive() && !next() && !press(kCGEventKeyDown, 0x05, 0, 0) && next());
    sys_end();
    CHECK(press(kCGEventKeyDown, 0x30, cmd, 0) && !next());

    // Without the permission the viewer says so and nothing is installed.
    if (!AXIsProcessTrusted()) {
        CHECK(planck_gui_system_keys(9, 1) == SYS_DENIED && !tap.started && !sys.on);
        CHECK(planck_gui_system_keys(9, 0) == SYS_OFF);
    } else {
        puts("This process has the Accessibility permission, so the refusal was not tested");
    }
    puts("macOS system keys passed: Cmd+Tab, both sides, Caps Lock, own chords, layout, hosting shortcut, injected, hang, no permission");
    return 0;
}
