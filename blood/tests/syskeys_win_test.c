// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// Standalone: clang -std=c11 -Wall -Wextra -Werror -Wno-unused-parameter syskeys_win_test.c -luser32 -lcomctl32 -lgdi32
// Synthetic events to the hook's own procedure. The hook thread is real, the hook isn't installed.
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "line %d failed: %s\n", __LINE__, #x); exit(1); \
} } while (0)

static HWND viewer = (HWND)(uintptr_t)1234, front;
static volatile LONG installed, refuse;
static HKL layout = (HKL)(uintptr_t)5;
static SHORT physical[256];

void *ui_win_hwnd_for_host(uint64_t host) { return host == 9 ? viewer : NULL; }
float blood_ui_ui_scale(uint64_t host) { (void)host; return 1; }

static HHOOK fake_install(DWORD thread) {
    CHECK(thread == 0);
    if (refuse) return NULL;
    InterlockedIncrement(&installed);
    return (HHOOK)(uintptr_t)7;
}

#define GetForegroundWindow() front
#define GetAsyncKeyState(k) physical[k]
#define SetWindowsHookExW(kind, proc, module, thread) fake_install(thread)
#define UnhookWindowsHookEx(h) (InterlockedDecrement(&installed), TRUE)
#define GetKeyboardLayout(t) layout
#define MapVirtualKeyExW(vk, kind, l) ((l) == layout && (vk) == VK_OEM_6 ? ']' : 0)
#define CallNextHookEx(h, c, w, l) 0
#include "../cmd/planck_gui/pointer_win.c"

// Whether the system gets the key.
static bool press(DWORD vk, DWORD scan, bool extended, bool down) {
    KBDLLHOOKSTRUCT k = { .vkCode = vk, .scanCode = scan,
        .flags = (extended ? LLKHF_EXTENDED : 0) | (down ? 0 : LLKHF_UP) };
    bool system = !hook_proc(HC_ACTION, down ? WM_KEYDOWN : WM_KEYUP, (LPARAM)&k);
    physical[vk] = down ? (SHORT)0x8000 : 0;
    if (vk == VK_LMENU || vk == VK_RMENU) physical[VK_MENU] = physical[vk];
    if (vk == VK_LCONTROL) physical[VK_CONTROL] = physical[vk];
    return system;
}

static uint32_t next(void) {
    uint32_t code;
    int32_t x, y;
    return planck_gui_keys_read(UINT64_MAX, &code, &x, &y) == 1 ? code : 0;
}

int main(void) {
    enum { TAB = 0x2b, A = 0x04, G = 0x0a, Q = 0x14, PAUSE = 0x48, NUM = 0x53, ALT = 0xe2, WIN = 0xe3, RSHIFT = 0xe5, RALT = 0xe6 };
    uint8_t usages[1024] = {0};
    usages[0x0f] = TAB; usages[0x10] = Q; usages[0x22] = G; usages[0x145] = NUM; usages[0x36] = RSHIFT;
    usages[512 + VK_LMENU] = ALT; usages[512 + VK_LWIN] = WIN; usages[512 + 256 + VK_LWIN] = WIN;
    usages[512 + VK_RSHIFT] = usages[512 + 256 + VK_RSHIFT] = RSHIFT; usages[512 + VK_PAUSE] = PAUSE;
    usages[512 + 256 + VK_RMENU] = RALT; usages[512 + VK_LCONTROL] = 0xe0; usages[512 + 'A'] = A;
    const uint8_t chords[] = {0, SYS_CTRL | SYS_ALT, G, 0, SYS_CTRL, A, 0, SYS_CTRL, 0x30, 1, SYS_CTRL, NUM};
    planck_gui_system_keys_setup(usages, sizeof usages, chords, sizeof chords);

    front = viewer;
    CHECK(press(VK_TAB, 0x0f, false, true) && press(VK_TAB, 0x0f, false, false) && !next());
    physical[VK_LCONTROL] = physical[VK_CONTROL] = (SHORT)0x8000; // held since before
    CHECK(planck_gui_system_keys(9, 1) == SYS_ON && installed == 1);
    CHECK(planck_gui_system_keys(9, 1) == SYS_ON && installed == 1);
    CHECK(press(VK_LCONTROL, 0x1d, false, false) && !next());

    // Alt+Tab and the Windows key.
    CHECK(press(VK_LMENU, 0x38, false, true) && next() == (EDGE_SYSTEM | ALT));
    CHECK(!press(VK_TAB, 0x0f, false, true) && next() == (EDGE_SYSTEM | TAB));
    CHECK(!press(VK_TAB, 0x0f, false, false) && next() == (EDGE_SYSTEM | EDGE_UP | TAB));
    CHECK(press(VK_LMENU, 0x38, false, false) && next() == (EDGE_SYSTEM | EDGE_UP | ALT));
    CHECK(!press(VK_LWIN, 0x5b, true, true) && !press(VK_LWIN, 0x5b, true, false));
    CHECK(next() == (EDGE_SYSTEM | WIN) && next() == (EDGE_SYSTEM | EDGE_UP | WIN));

    // Keys go by their place: the French A sits where Q is.
    CHECK(!press('A', 0x10, false, true) && next() == (EDGE_SYSTEM | Q));
    CHECK(!press('A', 0x10, false, false) && next() == (EDGE_SYSTEM | EDGE_UP | Q));
    // Num Lock and Pause share a scan code, and the right Shift comes flagged as extended.
    CHECK(!press(VK_NUMLOCK, 0x45, true, true) && next() == (EDGE_SYSTEM | NUM));
    CHECK(!press(VK_PAUSE, 0x45, false, true) && next() == (EDGE_SYSTEM | PAUSE));
    CHECK(!press(VK_NUMLOCK, 0x45, true, false) && next() && !press(VK_PAUSE, 0x45, false, false) && next());
    CHECK(press(VK_RSHIFT, 0x36, true, true) && next() == (EDGE_SYSTEM | RSHIFT));
    CHECK(press(VK_RSHIFT, 0x36, true, false) && next() == (EDGE_SYSTEM | EDGE_UP | RSHIFT));
    // The Shift Windows makes up, typed text and unknown keys are no keys.
    CHECK(press(VK_LSHIFT, 0x2a, true, true) && press(VK_PACKET, 0x22, false, true) && press(0x5f, 0x7f, false, true) && !next());

    // Planck's own chord stays, and AltGr types.
    press(VK_LCONTROL, 0x1d, false, true);
    press(VK_LMENU, 0x38, false, true);
    while (next()) {}
    CHECK(press('G', 0x22, false, true) && press('G', 0x22, false, false) && !next());
    press(VK_LMENU, 0x38, false, false);
    // By what the layout types: Ctrl+A where Q is, and a mark.
    while (next()) {}
    CHECK(press('A', 0x10, false, true) && press('A', 0x10, false, false) && !next());
    CHECK(press(VK_OEM_6, 0x22, false, true) && press(VK_OEM_6, 0x22, false, false) && !next());
    CHECK(planck_gui_key_layout(9, 'A' << 16 | 0x10) == A && planck_gui_key_layout(9, VK_OEM_6 << 16 | 0x22) == 0x30);
    // A hosting shortcut.
    CHECK(!press(VK_NUMLOCK, 0x45, true, true) && next() == (EDGE_SYSTEM | EDGE_HOTKEY));
    CHECK(!press(VK_NUMLOCK, 0x45, true, false) && !next());
    press(VK_RMENU, 0x38, true, true);
    while (next()) {}
    CHECK(!press('G', 0x22, false, true) && next() == (EDGE_SYSTEM | G));
    CHECK(!press('G', 0x22, false, false) && next());

    // A host on this PC injects its keys, and another window in front keeps all of its own.
    KBDLLHOOKSTRUCT own = { .vkCode = VK_TAB, .scanCode = 0x0f, .flags = LLKHF_INJECTED, .dwExtraInfo = INJECT_MARKER };
    CHECK(!hook_proc(HC_ACTION, WM_KEYDOWN, (LPARAM)&own) && !next());
    own.dwExtraInfo = 0; // another program's, such as an on-screen keyboard
    CHECK(hook_proc(HC_ACTION, WM_KEYDOWN, (LPARAM)&own) == 1 && next() == (EDGE_SYSTEM | TAB));
    front = NULL;
    CHECK(press(VK_LWIN, 0x5b, true, true) && !next());
    front = viewer;

    // Off again, over and over. The thread goes with its hook each time.
    CHECK(planck_gui_system_keys(9, 0) == SYS_OFF && installed == 0 && !hook.thread);
    CHECK(press(VK_TAB, 0x0f, false, true) && !next());
    for (int i = 0; i < 200; i++) {
        CHECK(planck_gui_system_keys(9, 1) == SYS_ON && installed == 1);
        CHECK(planck_gui_system_keys(9, 0) == SYS_OFF && installed == 0);
    }
    // The window is gone, and Windows refuses.
    CHECK(planck_gui_system_keys(9, 1) == SYS_ON && planck_gui_system_keys(1, 1) == SYS_FAILED && installed == 0);
    refuse = 1;
    CHECK(planck_gui_system_keys(9, 1) == SYS_FAILED && !hook.thread);
    CHECK(press(VK_LWIN, 0x5b, true, true) && !next());
    puts("Windows system keys passed: Alt+Tab, Windows key, places, own chords, layout, hosting shortcut, AltGr, injected, other window, 200 starts, refusal");
    return 0;
}
