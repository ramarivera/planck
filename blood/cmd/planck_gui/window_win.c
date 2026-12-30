// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
#define WIN32_LEAN_AND_MEAN
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <windows.h>
#include <stdint.h>

extern void *ui_win_hwnd_for_host(uint64_t host);

// The top left corner stays on the launcher, so that the window opens on its display.
int32_t planck_gui_window_place(uint64_t host, uint64_t over) {
    HWND w = (HWND)ui_win_hwnd_for_host(host), base = (HWND)ui_win_hwnd_for_host(over);
    RECT a, b;
    // A minimized window is parked far off every screen.
    if (!w || !base || IsIconic(base) || !GetWindowRect(w, &a) || !GetWindowRect(base, &b)) return 0;
    LONG dx = ((b.right - b.left) - (a.right - a.left)) / 2, dy = ((b.bottom - b.top) - (a.bottom - a.top)) / 2;
    return SetWindowPos(w, NULL, b.left + (dx > 0 ? dx : 0), b.top + (dy > 0 ? dy : 0), 0, 0,
                        SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE) != 0;
}

int32_t planck_gui_window_raise(uint64_t host, uint64_t from) {
    (void)from;
    HWND w = (HWND)ui_win_hwnd_for_host(host);
    if (!w) return 0;
    if (IsIconic(w)) ShowWindow(w, SW_RESTORE);
    return SetForegroundWindow(w) != 0;
}

// Full screen is a change of style and size, done when the call returns.
int32_t planck_gui_window_moving(uint64_t host) {
    (void)host;
    return 0;
}

// Any message ends the wait. It does nothing else.
int32_t planck_gui_window_wake(uint64_t host) {
    HWND w = (HWND)ui_win_hwnd_for_host(host);
    return w && PostMessageW(w, WM_NULL, 0, 0);
}

extern int32_t planck_gui_soft_drawing(uint64_t host);

// A graphics card is done with the launcher's last frame before the next is due.
int32_t planck_gui_window_unshown(uint64_t host) { return planck_gui_soft_drawing(host); }
