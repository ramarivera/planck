// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include <stdint.h>

static HWND owner;
static double x, y;
static LRESULT CALLBACK pointer_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                     UINT_PTR id, DWORD_PTR data);
static void release_mouse(void) {
    if (!owner) return;
    RAWINPUTDEVICE device = {1, 2, RIDEV_REMOVE, NULL};
    RegisterRawInputDevices(&device, 1, sizeof(device));
    ClipCursor(NULL);
    RemoveWindowSubclass(owner, pointer_proc, 1);
    owner = NULL;
}

static LRESULT CALLBACK pointer_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                     UINT_PTR id, DWORD_PTR data) {
    (void)id; (void)data;
    if (msg == WM_INPUT && GET_RAWINPUT_CODE_WPARAM(wp) == RIM_INPUT) {
        RAWINPUT raw;
        UINT len = sizeof(raw);
        if (GetRawInputData((HRAWINPUT)lp, RID_INPUT, &raw, &len, sizeof(RAWINPUTHEADER)) == sizeof(raw)
            && raw.header.dwType == RIM_TYPEMOUSE && !(raw.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE)) {
            x += raw.data.mouse.lLastX;
            y += raw.data.mouse.lLastY;
        }
    } else if (msg == WM_KILLFOCUS || msg == WM_NCDESTROY) {
        release_mouse();
    } else if (msg == WM_SETCURSOR && LOWORD(lp) == HTCLIENT) {
        SetCursor(NULL);
        return TRUE;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

int32_t planck_gui_pointer(uint64_t host, int32_t enable, double *dx, double *dy) {
    (void)host;
    HWND hwnd = GetFocus();
    if (!enable || !hwnd || GetAncestor(hwnd, GA_ROOT) != GetForegroundWindow()) {
        release_mouse();
        return 0;
    }
    if (owner != hwnd) {
        release_mouse();
        RECT bounds;
        if (!GetClientRect(hwnd, &bounds) || IsRectEmpty(&bounds)) return 0;
        MapWindowPoints(hwnd, NULL, (POINT *)&bounds, 2);
        RAWINPUTDEVICE device = {1, 2, 0, hwnd};
        if (!SetWindowSubclass(hwnd, pointer_proc, 1, 0)) return 0;
        owner = hwnd;
        if (!RegisterRawInputDevices(&device, 1, sizeof(device)) || !ClipCursor(&bounds)) {
            release_mouse();
            return 0;
        }
        x = y = 0;
        SetCursor(NULL);
    }
    *dx = x; *dy = y;
    x = y = 0;
    return 1;
}
