/* Copyright 2026 Planck Contributors. Licensed under Apache-2.0. */
#include <stdint.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

/* Blood 0.0.22's opaque host ID resolves through the window backend. */
extern void *ui_win_hwnd_for_host(uint64_t host);
#elif defined(__APPLE__)
/* Its NSWindow. The picture goes in the window it is given, not the key one. */
extern void *blood_mac_nswindow(uint64_t host);
#endif

#ifndef __linux__ /* video_linux.h */
uint64_t planck_gui_video_hwnd(uint64_t host) {
#ifdef _WIN32
    HWND hwnd = (HWND)ui_win_hwnd_for_host(host);
    if (!hwnd || !(GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_NOREDIRECTIONBITMAP)) return 0;
    return (uint64_t)(uintptr_t)hwnd;
#elif defined(__APPLE__)
    return (uint64_t)(uintptr_t)blood_mac_nswindow(host);
#else
    (void)host;
    return 0;
#endif
}
#endif

#ifdef _WIN32
int32_t planck_gui_window_fullscreen(uint64_t host) {
    HWND hwnd = (HWND)ui_win_hwnd_for_host(host);
    if (!hwnd) return -1;
    // Blood strips WS_OVERLAPPEDWINDOW on entry and restores it on exit.
    SetLastError(0);
    LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    if (!style && GetLastError()) return -1;
    return (style & WS_OVERLAPPEDWINDOW) == 0;
}

/* The video has a swapchain of its own, presented at interval 0 like Go's,
 * which has no refresh times on Windows and so ignores VSync there. */
int32_t planck_gui_present_now(uint64_t host, int32_t now) {
    (void)host;
    return now != 0;
}
#endif

#ifndef __APPLE__
/* Only macOS has a Dock that comes up over a full-screen window. */
int64_t planck_gui_presentation(int64_t next) {
    (void)next;
    return -1;
}
#endif
