// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// What the system-key hook of pointer_win.c and pointer_mac.m does with a key,
// as cmd/planck-client/syskeys.go decides it. The hook runs on a thread of its
// own and must answer at once, so what the answer needs is kept here, under
// the edge queue's lock.
#pragma once
#include <stdbool.h>
#include <string.h>
#include "window_keys.h"

// The GUI thread sleeps until something comes. A hook on another thread wakes it.
#ifdef SYS_WAKES
static void sys_wake(void);
#else
static inline void sys_wake(void) {}
#endif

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
    // modifiers m are held. hosting are the same for the hosting shortcuts:
    // the hook would hide them from the desktop, so it tells the GUI itself.
    uint16_t local[256], hosting[2][256];
    bool held[256]; // what the hook sent down
    // A key that isn't the host's belongs to this computer until it goes up,
    // whatever its modifiers do meanwhile.
    enum { KEY_FREE, KEY_HERE, KEY_HOTKEY } kept[256];
} sys;

// The usage of the US key that types c, as chords name their keys.
static inline uint8_t usage_of_char(uint32_t c) {
    static const char marks[] = "-=[]\\\0;'`,./";
    if (c >= 'A' && c <= 'Z') c += 32;
    if (c >= 'a' && c <= 'z') return (uint8_t)(0x04 + c - 'a');
    if (c >= '1' && c <= '9') return (uint8_t)(0x1e + c - '1');
    if (c == '0') return 0x27;
    for (uint8_t i = 0; c && i < sizeof marks - 1; i++) {
        if ((uint32_t)marks[i] == c) return (uint8_t)(0x2d + i);
    }
    return 0;
}

// usages is sys.usage. chords are triples of what keeps the key (0 for this
// computer, 1 and 2 for the hosting shortcuts), its modifiers and its usage.
void planck_gui_system_keys_setup(const uint8_t *usages, uint64_t count, const uint8_t *chords, uint64_t chord_bytes) {
    EDGE_LOCK();
    memset(sys.usage, 0, sizeof sys.usage);
    memcpy(sys.usage, usages, count < sizeof sys.usage ? count : sizeof sys.usage);
    memset(sys.local, 0, sizeof sys.local);
    memset(sys.hosting, 0, sizeof sys.hosting);
    for (uint64_t i = 0; i + 2 < chord_bytes; i += 3) {
        uint16_t *kept = chords[i] ? sys.hosting[(chords[i] - 1) & 1] : sys.local;
        kept[chords[i + 2]] |= (uint16_t)(1u << (chords[i + 1] & 15u));
    }
    EDGE_UNLOCK();
}

// Whether the OS must not see a key the hook sends on. Ctrl, Shift and Alt go
// to both, as the window tells its own shortcuts by them.
static inline bool sys_taken(uint8_t usage) {
    return usage < 0xe0 || usage == 0xe3 || usage == 0xe7;
}

// Whether the OS must not see this event. layout is the usage of the letter or
// mark the key types in the active layout, 0 for none: Planck's own shortcuts
// go by that, the host by the key's place. chord is the Ctrl, Alt and Shift the
// OS holds.
static inline bool sys_edge(uint8_t usage, uint8_t layout, bool down, unsigned chord, bool alt_gr) {
    bool take = false, told = false;
    EDGE_LOCK();
    if (!sys.on || !usage) goto out;
    if (!sys.hung && edge_time_ns() - sys.alive_ns > SYS_HANG_NS) {
        // Read as an overflow, which has the GUI let go of all it sent.
        sys.hung = true;
        edge_count = 257;
    }
    if (sys.kept[usage]) {
        take = sys.kept[usage] == KEY_HOTKEY;
        if (!down) sys.kept[usage] = KEY_FREE;
        goto out;
    }
    if (sys.hung) {
        if (!down) sys.held[usage] = false;
        goto out;
    }
    bool was = sys.held[usage];
    // The hook keeps Cmd and the Windows key from the OS, so it knows of them itself.
    if (sys.held[0xe3] || sys.held[0xe7]) chord |= SYS_META;
    if (down && !was && !alt_gr) {
        for (unsigned i = 0; i < 2; i++) {
            if (!((sys.hosting[i][usage] | sys.hosting[i][layout]) & (1u << chord))) continue;
            sys.kept[usage] = KEY_HOTKEY;
            push_edge(EDGE_SYSTEM | EDGE_HOTKEY | i, 0, 0);
            told = true;
            take = true;
            goto out;
        }
        if ((sys.local[usage] | sys.local[layout]) & (1u << chord)) {
            sys.kept[usage] = KEY_HERE;
            goto out;
        }
    }
    if (down == was) {
        // A repeat, or the release of a key the window has.
        take = down && sys_taken(usage);
        goto out;
    }
    sys.held[usage] = down;
    push_edge(EDGE_SYSTEM | usage | (down ? 0u : EDGE_UP), 0, 0);
    told = true;
    take = sys_taken(usage);
out:
    EDGE_UNLOCK();
    if (told) sys_wake();
    return take;
}

// Before the hook goes in. held are the keys down now, by usage.
static inline void sys_begin(const bool held[256]) {
    EDGE_LOCK();
    memset(sys.held, 0, sizeof sys.held);
    for (int i = 0; i < 256; i++) sys.kept[i] = held[i] ? KEY_HERE : KEY_FREE;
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
        for (int i = 0; i < 256; i++) if (sys.held[i]) sys.kept[i] = KEY_HERE;
        memset(sys.held, 0, sizeof sys.held);
        sys.hung = false;
    }
    sys.alive_ns = edge_time_ns();
    EDGE_UNLOCK();
    return hung;
}
