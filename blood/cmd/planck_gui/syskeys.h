// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// What the system-key hook of pointer_win.c and pointer_mac.m does with a key,
// as cmd/planck-client/syskeys.go decides it. The hook runs on a thread of its
// own and must answer at once, so what the answer needs is kept here, under
// the edge queue's lock.
#pragma once
#include <stdbool.h>
#include <string.h>
#include "window_keys.h"

// A chord's modifiers, whichever side holds them.
enum { SYS_CTRL = 1, SYS_ALT = 2, SYS_SHIFT = 4, SYS_META = 8 };

// The answers of planck_gui_system_keys.
enum {
    SYS_OFF = 0,
    SYS_ON = 1,
    SYS_AGAIN = 2,        // took the keyboard back after a hang
    SYS_DENIED = -1,      // macOS wants the Accessibility permission
    SYS_DENIED_BOTH = -2, // and Input Monitoring
    SYS_NO_PROTOCOL = -3, // this Wayland compositor can't
    SYS_TAKEN = -4,       // another X11 client holds the keyboard
    SYS_FAILED = -5,
};

// The GUI thread says it is alive in every pass of its loop, a few milliseconds
// apart. Once it hangs nobody sends what the hook takes, so the keyboard goes
// back to its owner.
#define SYS_HANG_NS 1000000000ull

static struct {
    bool on, hung;
    uint64_t alive_ns;
    // Windows: the usage of each scan code, E0 added as 0x100, then of each
    // virtual key. macOS: of each key code.
    uint8_t usage[1024];
    // Bit m of local[u] keeps the key with usage u here while a chord's
    // modifiers m are held.
    uint16_t local[256];
    // The keys the hook sent down, and those held since before it began,
    // which are not the host's until they go up.
    bool held[256], blocked[256];
} sys;

// usages is sys.usage, chords pairs of modifiers and usage.
void planck_gui_system_keys_setup(const uint8_t *usages, uint64_t count, const uint8_t *chords, uint64_t chord_bytes) {
    EDGE_LOCK();
    memset(sys.usage, 0, sizeof sys.usage);
    memcpy(sys.usage, usages, count < sizeof sys.usage ? count : sizeof sys.usage);
    memset(sys.local, 0, sizeof sys.local);
    for (uint64_t i = 0; i + 1 < chord_bytes; i += 2) sys.local[chords[i + 1]] |= (uint16_t)(1u << (chords[i] & 15u));
    EDGE_UNLOCK();
}

// Whether the OS must not see a key the hook sends on. Ctrl, Shift and Alt go
// to both, as the window tells its own shortcuts by them.
static inline bool sys_taken(uint8_t usage) {
    return usage < 0xe0 || usage == 0xe3 || usage == 0xe7;
}

// Whether the OS must not see this event. chord is the Ctrl, Alt and Shift the
// OS holds.
static inline bool sys_edge(uint8_t usage, bool down, unsigned chord, bool alt_gr) {
    bool take = false;
    EDGE_LOCK();
    if (!sys.on || !usage) goto out;
    if (!sys.hung && edge_time_ns() - sys.alive_ns > SYS_HANG_NS) {
        // Read as an overflow, which has the GUI let go of all it sent.
        sys.hung = true;
        edge_count = 257;
    }
    if (sys.hung) goto out;
    if (sys.blocked[usage]) {
        sys.blocked[usage] = down;
        goto out;
    }
    bool was = sys.held[usage];
    // The hook keeps Cmd and the Windows key from the OS, so it knows of them itself.
    if (sys.held[0xe3] || sys.held[0xe7]) chord |= SYS_META;
    if (down && !was && !alt_gr && (sys.local[usage] & (1u << chord))) goto out;
    if (down == was) {
        // A repeat, or the release of a key the window has.
        take = down && sys_taken(usage);
        goto out;
    }
    sys.held[usage] = down;
    push_edge(EDGE_SYSTEM | usage | (down ? 0u : EDGE_UP), 0, 0);
    take = sys_taken(usage);
out:
    EDGE_UNLOCK();
    return take;
}

// Before the hook goes in. held are the keys down now, by usage.
static inline void sys_begin(const bool held[256]) {
    EDGE_LOCK();
    memset(sys.held, 0, sizeof sys.held);
    memcpy(sys.blocked, held, sizeof sys.blocked);
    sys.alive_ns = edge_time_ns();
    sys.hung = false;
    sys.on = true;
    EDGE_UNLOCK();
}

// Whatever is still queued is dropped. The GUI lets go of what it sent.
static inline void sys_end(void) {
    EDGE_LOCK();
    if (sys.on) edge_count = 0;
    sys.on = sys.hung = false;
    EDGE_UNLOCK();
}

// The GUI's sign of life. Returns whether it had hung.
static inline bool sys_alive(void) {
    EDGE_LOCK();
    bool hung = sys.hung;
    if (hung) {
        // What is still held went to the host once already.
        for (int i = 0; i < 256; i++) sys.blocked[i] |= sys.held[i];
        memset(sys.held, 0, sizeof sys.held);
        sys.hung = false;
    }
    sys.alive_ns = edge_time_ns();
    EDGE_UNLOCK();
    return hung;
}
