// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// Standalone on any system: clang -std=c11 -Wall -Wextra -Werror syskeys_test.c && ./a.out
// The answers of the system-key hook, after cmd/planck-client/syskeys_test.go. No hook is installed.
#include "../cmd/planck_gui/syskeys.h"
#include <stdio.h>
#include <stdlib.h>

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "line %d failed: %s\n", __LINE__, #x); exit(1); \
} } while (0)

static uint64_t now = 1;
static uint64_t edge_time_ns(void) { return now; }

enum { A = 0x04, D = 0x07, M = 0x10, O = 0x12, F3 = 0x3c, SEMICOLON = 0x33, TAB = 0x2b, ESC = 0x29, ENTER = 0x28, KP_ENTER = 0x58,
       LCTRL = 0xe0, LSHIFT, LALT, LGUI, RCTRL, RSHIFT, RALT, RGUI };

static int32_t x, y;
static uint32_t next(void) {
    uint32_t code;
    int32_t got = planck_gui_keys_read(UINT64_MAX, &code, &x, &y);
    return got == 1 ? code : got < 0 ? UINT32_MAX : 0;
}

static void begin(void) {
    static const bool none[256];
    while (next()) {}
    sys_begin(none);
}

// Whether the OS gets the event, and what goes to the host: 1 for the event, 0 for nothing.
static void step(int line, uint8_t usage, bool down, unsigned chord, bool to_os, bool to_host) {
    bool os = !sys_edge(usage, 0, down, chord, false);
    uint32_t want = to_host ? EDGE_SYSTEM | usage | (down ? 0 : EDGE_UP) : 0, got = next();
    if (os == to_os && got == want && !next()) return;
    fprintf(stderr, "line %d: key %#x down %d: OS %d, queued %#x\n", line, usage, down, os, got);
    exit(1);
}
#define STEP(...) step(__LINE__, __VA_ARGS__)

int main(void) {
    // Off, everything is the OS's.
    STEP(TAB, true, SYS_ALT, true, false);

    // Cmd+Tab and the Windows key go to the host alone, Ctrl, Shift and Alt to both. No repeats.
    begin();
    STEP(LGUI, true, 0, false, true);
    STEP(TAB, true, 0, false, true);
    STEP(TAB, true, 0, false, false);
    STEP(TAB, false, 0, false, true);
    STEP(LGUI, false, 0, false, true);
    STEP(LALT, true, 0, true, true);
    STEP(ESC, true, SYS_ALT, false, true);
    STEP(ESC, false, SYS_ALT, false, true);
    STEP(LALT, false, SYS_ALT, true, true);
    // Each side by itself, and the keypad's Enter as itself.
    for (int i = 0; i < 4; i++) {
        bool os = i != 3;
        STEP((uint8_t)(LCTRL + i), true, 0, os, true);
        STEP((uint8_t)(RCTRL + i), true, 0, os, true);
        STEP((uint8_t)(LCTRL + i), false, 0, os, true);
        STEP((uint8_t)(RCTRL + i), false, 0, os, true);
    }
    STEP(KP_ENTER, true, 0, false, true);
    STEP(ENTER, true, 0, false, true);
    // A key with no place on the host.
    STEP(0, true, 0, true, false);

    // Planck's own chords stay here, even with modifiers held since before.
    const uint8_t chords[] = {0, SYS_CTRL | SYS_ALT, O, 0, SYS_CTRL | SYS_ALT | SYS_SHIFT, D, 0, SYS_META, A,
        0, SYS_CTRL | SYS_ALT, M, 2, SYS_CTRL, F3};
    const uint8_t usages[] = {0};
    planck_gui_system_keys_setup(usages, sizeof usages, chords, sizeof chords);
    begin();
    STEP(O, true, SYS_CTRL | SYS_ALT, true, false);
    STEP(O, true, SYS_CTRL | SYS_ALT, true, false);
    STEP(O, false, SYS_CTRL | SYS_ALT, true, false);
    STEP(D, true, SYS_CTRL | SYS_ALT | SYS_SHIFT, true, false);
    STEP(D, false, SYS_CTRL | SYS_ALT | SYS_SHIFT, true, false);
    STEP(D, true, SYS_CTRL | SYS_ALT, false, true);
    STEP(D, false, SYS_CTRL | SYS_ALT, false, true);
    STEP(O, true, SYS_CTRL, false, true);
    STEP(O, false, SYS_CTRL, false, true);
    // The hook keeps Cmd from the OS, and still knows Cmd+A.
    STEP(RGUI, true, 0, false, true);
    STEP(A, true, 0, true, false);
    STEP(A, false, 0, true, false);
    STEP(RGUI, false, 0, false, true);
    // AltGr types with Ctrl and Alt down. That is no chord.
    CHECK(sys_edge(O, 0, true, SYS_CTRL | SYS_ALT, true) && next() == (EDGE_SYSTEM | O));
    CHECK(sys_edge(O, 0, false, SYS_CTRL | SYS_ALT, true) && next() == (EDGE_SYSTEM | EDGE_UP | O));

    // Ctrl goes up first: the key is still this computer's, its repeats too, until it goes up.
    STEP(O, true, SYS_CTRL | SYS_ALT, true, false);
    STEP(O, true, 0, true, false);
    STEP(O, false, 0, true, false);
    STEP(O, true, 0, false, true);
    STEP(O, false, 0, false, true);
    // A French keyboard types M where the US one has the semicolon.
    CHECK(!sys_edge(SEMICOLON, M, true, SYS_CTRL | SYS_ALT, false) && !next());
    CHECK(!sys_edge(SEMICOLON, M, false, 0, false) && !next());
    CHECK(sys_edge(SEMICOLON, M, true, 0, false) && next() == (EDGE_SYSTEM | SEMICOLON));
    CHECK(sys_edge(SEMICOLON, M, false, 0, false) && next());
    const char typed[] = "aZ190-=[]\\;'`,./ \t";
    const uint8_t places[] = {A, 0x1d, 0x1e, 0x26, 0x27, 0x2d, 0x2e, 0x2f, 0x30, 0x31, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38, 0, 0};
    for (int i = 0; typed[i]; i++) CHECK(usage_of_char((unsigned char)typed[i]) == places[i]);
    CHECK(!usage_of_char(0) && !usage_of_char(0xe9));
    // A hosting shortcut goes to the GUI alone, once.
    CHECK(sys_edge(F3, 0, true, SYS_CTRL, false) && next() == (EDGE_SYSTEM | EDGE_HOTKEY | 1));
    CHECK(sys_edge(F3, 0, true, 0, false) && sys_edge(F3, 0, false, 0, false) && !next());
    STEP(F3, true, 0, false, true);
    STEP(F3, false, 0, false, true);

    // Held since before the hook: its repeats and its release are the window's, its next press the host's.
    bool held[256] = {[TAB] = true, [LALT] = true};
    sys_begin(held);
    STEP(TAB, true, SYS_ALT, true, false);
    STEP(TAB, false, SYS_ALT, true, false);
    STEP(LALT, false, SYS_ALT, true, false);
    STEP(TAB, true, 0, false, true);

    // Stopping forgets what is queued and lets every key through.
    CHECK(sys_edge(ESC, 0, true, 0, false));
    sys_end();
    CHECK(!next());
    STEP(TAB, false, 0, true, false);
    STEP(TAB, true, SYS_ALT, true, false);

    // The GUI hangs with Tab down: the keyboard is the OS's until it is back, and then the GUI reads
    // an overflow, which has it let go of everything.
    begin();
    STEP(TAB, true, SYS_ALT, false, true);
    now += SYS_HANG_NS;
    STEP(ESC, true, 0, false, true);
    now += 1;
    CHECK(!sys_edge(LGUI, 0, true, 0, false));
    CHECK(!sys_edge(TAB, 0, true, SYS_ALT, false) && !sys_edge(ESC, 0, false, 0, false));
    CHECK(sys_alive() && next() == UINT32_MAX && !next());
    // Escape went up during the hang, so its next press is the host's.
    STEP(ESC, true, 0, false, true);
    STEP(ESC, false, 0, false, true);
    STEP(TAB, true, SYS_ALT, true, false);
    STEP(TAB, false, SYS_ALT, true, false);
    STEP(TAB, true, SYS_ALT, false, true);
    for (int i = 0; i < 10; i++) {
        now += SYS_HANG_NS / 2;
        CHECK(!sys_alive());
    }
    STEP(TAB, false, SYS_ALT, false, true);
    sys_end();
    puts("System keys passed: Alt+Tab, Cmd+Tab, both sides, own chords, layout, hosting shortcut, AltGr, held before, stop, hang");
    return 0;
}
