// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// Immersive mode on macOS, included in pointer_mac.m. An event tap ahead of the
// Dock and WindowServer's shortcuts, run by a thread of its own. macOS drops
// the tap with the process, so a crash frees the keyboard.
#pragma once
#import <ApplicationServices/ApplicationServices.h>
#include <pthread.h>
#include <stdatomic.h>
#include "syskeys.h"

#define INJECT_MARKER 0x504C4E4B // planck.input.INJECT_MARKER

static struct {
    pthread_t thread;
    bool started;
    atomic_bool stopping;
    int32_t result;
    dispatch_semaphore_t ready;
    CFMachPortRef port;
    CFRunLoopRef loop;
} tap;

// Whether the system must not see this key event.
static bool tap_takes(CGEventType type, CGEventRef e) {
    if (CGEventGetIntegerValueField(e, kCGEventSourceUserData) == INJECT_MARKER) return false;
    int64_t code = CGEventGetIntegerValueField(e, kCGKeyboardEventKeycode);
    if (code < 0 || code > 127) return false;
    uint8_t usage = sys.usage[code];
    CGEventFlags flags = CGEventGetFlags(e);
    unsigned chord = (flags & kCGEventFlagMaskControl ? SYS_CTRL : 0) | (flags & kCGEventFlagMaskAlternate ? SYS_ALT : 0) |
        (flags & kCGEventFlagMaskShift ? SYS_SHIFT : 0);
    if (type != kCGEventFlagsChanged) return sys_edge(usage, type == kCGEventKeyDown, chord, false);
    if (code == 0x39) {
        // Caps Lock tells of each press alone, which toggles the host's.
        bool down = sys_edge(usage, true, chord, false);
        return sys_edge(usage, false, chord, false) || down;
    }
    static const struct { uint8_t code; uint32_t device; CGEventFlags any; } modifiers[] = {
        {0x3b, NX_DEVICELCTLKEYMASK, kCGEventFlagMaskControl}, {0x3e, NX_DEVICERCTLKEYMASK, kCGEventFlagMaskControl},
        {0x38, NX_DEVICELSHIFTKEYMASK, kCGEventFlagMaskShift}, {0x3c, NX_DEVICERSHIFTKEYMASK, kCGEventFlagMaskShift},
        {0x37, NX_DEVICELCMDKEYMASK, kCGEventFlagMaskCommand}, {0x36, NX_DEVICERCMDKEYMASK, kCGEventFlagMaskCommand},
        {0x3a, NX_DEVICELALTKEYMASK, kCGEventFlagMaskAlternate}, {0x3d, NX_DEVICERALTKEYMASK, kCGEventFlagMaskAlternate},
    };
    const CGEventFlags devices = 0x207f;
    for (size_t i = 0; i < sizeof modifiers / sizeof *modifiers; i++) {
        if (modifiers[i].code != code) continue;
        // A keyboard that sets no device bits says only that one of the pair is down.
        bool down = (flags & modifiers[i].device) || (!(flags & devices) && (flags & modifiers[i].any));
        return sys_edge(usage, down, chord, false);
    }
    return false;
}

static CGEventRef tap_event(CGEventTapProxy proxy, CGEventType type, CGEventRef e, void *unused) {
    (void)proxy; (void)unused;
    if (type == kCGEventTapDisabledByTimeout || type == kCGEventTapDisabledByUserInput) {
        // macOS turns off a tap it found slow, or on secure input.
        if (tap.port && !atomic_load(&tap.stopping)) CGEventTapEnable(tap.port, true);
        return e;
    }
    if (type != kCGEventKeyDown && type != kCGEventKeyUp && type != kCGEventFlagsChanged) return e;
    return tap_takes(type, e) ? NULL : e;
}

static void *tap_main(void *unused) {
    (void)unused;
    const CGEventMask keys = CGEventMaskBit(kCGEventKeyDown) | CGEventMaskBit(kCGEventKeyUp) | CGEventMaskBit(kCGEventFlagsChanged);
    tap.port = CGEventTapCreate(kCGHIDEventTap, kCGHeadInsertEventTap, kCGEventTapOptionDefault, keys, tap_event, NULL);
    if (!tap.port) tap.port = CGEventTapCreate(kCGSessionEventTap, kCGHeadInsertEventTap, kCGEventTapOptionDefault, keys, tap_event, NULL);
    CFRunLoopSourceRef source = tap.port ? CFMachPortCreateRunLoopSource(NULL, tap.port, 0) : NULL;
    if (!source) {
        if (tap.port) CFRelease(tap.port);
        tap.port = NULL;
        tap.result = SYS_DENIED_BOTH;
        dispatch_semaphore_signal(tap.ready);
        return NULL;
    }
    tap.loop = CFRunLoopGetCurrent();
    CFRunLoopAddSource(tap.loop, source, kCFRunLoopCommonModes);
    CGEventTapEnable(tap.port, true);
    tap.result = SYS_ON;
    dispatch_semaphore_signal(tap.ready);
    while (!atomic_load(&tap.stopping)) CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.25, false);
    CGEventTapEnable(tap.port, false);
    CFRunLoopRemoveSource(tap.loop, source, kCFRunLoopCommonModes);
    CFMachPortInvalidate(tap.port);
    CFRelease(source);
    CFRelease(tap.port);
    tap.port = NULL;
    return NULL;
}

static void tap_stop(void) {
    if (!tap.started) return;
    // From here the tap lets every key through, even before it is gone.
    sys_end();
    atomic_store(&tap.stopping, true);
    CFRunLoopStop(tap.loop);
    pthread_join(tap.thread, NULL);
    tap.started = false;
}

static int32_t tap_start(void) {
    if (!AXIsProcessTrusted()) return SYS_DENIED;
    bool held[256] = {false};
    for (CGKeyCode code = 0; code < 128; code++) {
        if (CGEventSourceKeyState(kCGEventSourceStateCombinedSessionState, code)) held[sys.usage[code]] = true;
    }
    tap.ready = dispatch_semaphore_create(0);
    atomic_store(&tap.stopping, false);
    sys_begin(held);
    if (pthread_create(&tap.thread, NULL, tap_main, NULL)) {
        sys_end();
        return SYS_FAILED;
    }
    dispatch_semaphore_wait(tap.ready, DISPATCH_TIME_FOREVER);
    if (tap.result == SYS_ON) {
        tap.started = true;
        return SYS_ON;
    }
    pthread_join(tap.thread, NULL);
    sys_end();
    return tap.result;
}

int32_t planck_gui_system_keys(uint64_t host, int32_t on) {
    (void)host;
    if (!on) {
        tap_stop();
        return SYS_OFF;
    }
    if (tap.started) return sys_alive() ? SYS_AGAIN : SYS_ON;
    return tap_start();
}
