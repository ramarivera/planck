// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// Standalone Win32 test. Link user32. No live cursor or window operations.
#define _WIN32_WINNT 0x0A00
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include <assert.h>
#include <stdint.h>

static HWND gui = (HWND)1, front = (HWND)1;
void *ui_win_hwnd_for_host(uint64_t host) { return host == 9 ? gui : NULL; }
static RECT desktop = {-1920, 0, 1920, 1080};
static RECT simulated_clip, simulated_client = {0, 0, 1200, 900};
static LONG origin = -1500;
static DWORD flags;
static int writes, hooks, fail_write, fail_map, clears;
static DPI_AWARENESS_CONTEXT context = DPI_AWARENESS_CONTEXT_UNAWARE;

static DPI_AWARENESS_CONTEXT switch_dpi(DPI_AWARENESS_CONTEXT next) {
    DPI_AWARENESS_CONTEXT prev = context;
    context = next;
    return prev;
}

static BOOL put(const RECT *r) {
    assert(context == DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE);
    if (fail_write) return FALSE;
    writes++;
    if (!r) clears++;
    simulated_clip = r ? *r : desktop;
    return TRUE;
}

static int map_points(POINT *p) {
    assert(context == DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE);
    if (fail_map) {
        SetLastError(ERROR_INVALID_WINDOW_HANDLE);
        return 0;
    }
    p[0].x += origin;
    p[1].x += origin;
    return origin;
}

#define SetThreadDpiAwarenessContext(c) switch_dpi(c)
#define GetFocus() gui
#define GetForegroundWindow() front
#define GetAncestor(h, f) (h)
#define GetWindowThreadProcessId(h, p) (*(p) = GetCurrentProcessId(), GetCurrentThreadId())
#define IsWindowVisible(h) TRUE
#define IsIconic(h) FALSE
#define GetClassNameW(h, n, s) lstrcpyW(n, L"BloodUiWindowClass")
#define GetGUIThreadInfo(t, i) ((i)->flags = flags, TRUE)
#define GetClientRect(h, r) (*(r) = simulated_client, TRUE)
#define MapWindowPoints(h, d, p, n) map_points(p)
#define GetSystemMetrics(m) ((m) == SM_XVIRTUALSCREEN ? -1920 : \
    (m) == SM_YVIRTUALSCREEN ? 0 : (m) == SM_CXVIRTUALSCREEN ? 3840 : 1080)
#define GetClipCursor(r) (*(r) = simulated_clip, TRUE)
#define ClipCursor(r) put(r)
#define SetWindowSubclass(h, f, i, d) (++hooks == 1)
#define RemoveWindowSubclass(h, f, i) ((void)--hooks)
#define DefSubclassProc(h, m, w, l) 0
#include "../cmd/planck_gui/confine_win.c"

static int tick(int on) {
    int result = planck_gui_confine(9, on, 800, 600, 100, 50, 600, 500);
    assert(context == DPI_AWARENESS_CONTEXT_UNAWARE);
    return result;
}

int main(void) {
    RECT prior = {-1100, 0, -100, 900};
    RECT expected = {-1100, 75, -450, 825};
    simulated_clip = prior;
    assert(tick(1) == 1 && EqualRect(&simulated_clip, &expected));
    assert(tick(1) == 1 && writes == 1);
    simulated_client.right = 1000;
    assert(tick(1) == 1 && simulated_clip.right == -625);
    confine_proc(gui, WM_KILLFOCUS, 0, 0, 4, 0);
    assert(EqualRect(&simulated_clip, &prior) && clears == 0);
    front = NULL;
    assert(tick(1) == 0 && hooks == 0);
    front = gui;
    flags = GUI_INMENUMODE;
    assert(tick(1) == 0);
    flags = 0;
    assert(tick(1) == 1);
    simulated_clip = desktop;
    assert(tick(1) == 0 && writes == 4);
    assert(tick(0) == 0 && hooks == 0);

    origin = 0;
    assert(tick(1) == 1 && simulated_clip.left == 125);
    fail_write = 1;
    assert(tick(0) == -1 && hooks == 1);
    fail_write = 0;
    assert(tick(0) == 0 && clears == 1 && hooks == 0);
    assert(tick(1) == 1);
    fail_map = 1;
    assert(tick(1) == 0 && clears == 2 && hooks == 0);
    fail_map = 0;
    assert(tick(1) == 1);
    confine_proc(gui, WM_NCDESTROY, 0, 0, 4, 0);
    assert(clears == 3 && hooks == 0);
    return 0;
}
