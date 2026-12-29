// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include <stdint.h>
#include <math.h>

extern void *ui_win_hwnd_for_host(uint64_t host);

// One stream on the GUI thread. ClipCursor is shared desktop state.
static struct {
    HWND window;
    RECT prior, applied;
    BOOL unrestricted, held;
} clip;

static BOOL check_clip(void) {
    RECT current;
    if (!GetClipCursor(&current)) return FALSE;
    if (!EqualRect(&current, &clip.applied)) {
        // Another writer won. The GUI clears the lock request on failure.
        clip.held = FALSE;
        return FALSE;
    }
    return TRUE;
}

static void restore_clip(void) {
    if (clip.held && check_clip() &&
        ClipCursor(clip.unrestricted ? NULL : &clip.prior))
        clip.held = FALSE;
}

static LRESULT CALLBACK confine_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                     UINT_PTR id, DWORD_PTR data) {
    (void)data;
    if (hwnd == clip.window &&
        (msg == WM_KILLFOCUS || msg == WM_NCDESTROY || msg == WM_CANCELMODE ||
         msg == WM_ENTERMENULOOP || msg == WM_ENTERSIZEMOVE ||
         msg == WM_WINDOWPOSCHANGING || msg == WM_DPICHANGED ||
         msg == WM_MOVE || msg == WM_SIZE ||
         (msg == WM_ACTIVATE && LOWORD(wp) == WA_INACTIVE) ||
         (msg == WM_ACTIVATEAPP && !wp) || (msg == WM_SHOWWINDOW && !wp))) {
        DPI_AWARENESS_CONTEXT old =
            SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE);
        if (old) {
            restore_clip();
            SetThreadDpiAwarenessContext(old);
        }
        if (msg == WM_NCDESTROY) {
            RemoveWindowSubclass(hwnd, confine_proc, id);
            clip.window = NULL;
        }
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

static void detach(void) {
    restore_clip();
    if (!clip.held && clip.window) {
        RemoveWindowSubclass(clip.window, confine_proc, 4);
        clip.window = NULL;
    }
}

static BOOL eligible(HWND hwnd) {
    WCHAR name[64];
    DWORD pid = 0;
    GUITHREADINFO info = {0};
    info.cbSize = sizeof(info);
    return hwnd && hwnd == GetForegroundWindow() && hwnd == GetFocus() &&
        GetAncestor(hwnd, GA_ROOT) == hwnd &&
        GetWindowThreadProcessId(hwnd, &pid) == GetCurrentThreadId() &&
        pid == GetCurrentProcessId() && IsWindowVisible(hwnd) && !IsIconic(hwnd) &&
        GetClassNameW(hwnd, name, 64) && !lstrcmpW(name, L"BloodUiWindowClass") &&
        GetGUIThreadInfo(GetCurrentThreadId(), &info) &&
        !(info.flags & (GUI_INMENUMODE | GUI_SYSTEMMENUMODE |
                        GUI_POPUPMENUMODE | GUI_INMOVESIZE));
}

static LONG edge(double value, double extent, LONG pixels) {
    if (value <= 0) return 0;
    if (value >= extent) return pixels;
    return (LONG)(value / extent * pixels + 0.5);
}

static BOOL picture(HWND hwnd, double vw, double vh, double x, double y,
                    double w, double h, RECT *out) {
    RECT client;
    if (!isfinite(vw) || !isfinite(vh) || !isfinite(x) || !isfinite(y) ||
        !isfinite(x + w) || !isfinite(y + h) ||
        !(vw > 0 && vh > 0 && w > 0 && h > 0) ||
        !GetClientRect(hwnd, &client) || IsRectEmpty(&client)) return FALSE;

    // Scale edges independently from scene units to current client pixels.
    // Map both corners together for mirrored windows and negative origins.
    RECT r = {edge(x, vw, client.right), edge(y, vh, client.bottom),
              edge(x + w, vw, client.right), edge(y + h, vh, client.bottom)};
    if (IsRectEmpty(&r)) return FALSE;
    SetLastError(ERROR_SUCCESS);
    if (!MapWindowPoints(hwnd, NULL, (POINT *)&r, 2) && GetLastError())
        return FALSE;
    *out = r;
    return TRUE;
}

static BOOL hold(HWND hwnd, RECT area) {
    if (!clip.held) {
        LONG x = GetSystemMetrics(SM_XVIRTUALSCREEN);
        LONG y = GetSystemMetrics(SM_YVIRTUALSCREEN);
        RECT desktop = {x, y, x + GetSystemMetrics(SM_CXVIRTUALSCREEN),
                        y + GetSystemMetrics(SM_CYVIRTUALSCREEN)};
        if (IsRectEmpty(&desktop) || !GetClipCursor(&clip.prior)) return FALSE;
        clip.unrestricted = EqualRect(&desktop, &clip.prior);
    }
    RECT target;
    if (!IntersectRect(&target, &area, &clip.prior) ||
        !eligible(hwnd)) return FALSE;

    if (!clip.window) {
        if (!SetWindowSubclass(hwnd, confine_proc, 4, 0)) return FALSE;
        clip.window = hwnd;
    }
    if (clip.held) {
        if (!check_clip()) return FALSE;
        if (EqualRect(&target, &clip.applied)) return TRUE;
    } else {
        RECT current;
        if (!GetClipCursor(&current) || !EqualRect(&current, &clip.prior))
            return FALSE;
        if (EqualRect(&target, &clip.prior)) return TRUE;
    }
    if (!ClipCursor(&target)) return FALSE;
    clip.applied = target;
    clip.held = TRUE;
    return TRUE;
}

// Pass scene.vp() and video_rect in the same units. Enable only while
// focused, accepting stream input, in .Confined and outside app menus.
// Disable before raw capture, on pause and at shutdown. Returns 1 when
// confined, 0 when inactive, -1 if restoration still needs a retry.
int32_t planck_gui_confine(uint64_t host, int32_t enable, double vw, double vh,
                           double x, double y, double w, double h) {
    DPI_AWARENESS_CONTEXT old =
        SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE);
    if (!old) return clip.held ? -1 : 0;
    HWND hwnd = enable ? (HWND)ui_win_hwnd_for_host(host) : NULL;
    RECT area;
    BOOL active = FALSE;
    if (enable && eligible(hwnd) &&
        ((!clip.window && !clip.held) || clip.window == hwnd) &&
        picture(hwnd, vw, vh, x, y, w, h, &area)) {
        active = hold(hwnd, area);
    }
    if (!active) detach();
    SetThreadDpiAwarenessContext(old);
    return active ? 1 : clip.held ? -1 : 0;
}
