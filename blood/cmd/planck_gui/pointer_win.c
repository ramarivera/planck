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

#include "window_keys.h"

static uint64_t edge_time_ns(void) {
    LARGE_INTEGER ticks, hz;
    if (!QueryPerformanceFrequency(&hz) || hz.QuadPart <= 0 || !QueryPerformanceCounter(&ticks)) return 0;
    uint64_t t = (uint64_t)ticks.QuadPart, f = (uint64_t)hz.QuadPart;
    return t / f * 1000000000ULL + t % f * 1000000000ULL / f;
}

static HWND key_owner;
static LRESULT CALLBACK key_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                 UINT_PTR id, DWORD_PTR data) {
    (void)data;
    if (msg == WM_KILLFOCUS || msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd, key_proc, id);
        key_owner = NULL;
        edge_count = 0;
    } else if (hwnd == GetFocus() && GetAncestor(hwnd, GA_ROOT) == GetForegroundWindow()
               && (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN || msg == WM_KEYUP || msg == WM_SYSKEYUP)) {
        int down = msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN;
        if (!down || !(lp & (1L << 30))) {
            // Set-1 scan code and E0 flag, with VK only for scanless keys.
            window_edge((((uint32_t)lp >> 16) & 0x1ffu) | (((uint32_t)wp & 255u) << 16), down);
        }
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

int32_t planck_gui_keys_enable(int32_t enable) {
    HWND hwnd = enable ? GetFocus() : NULL;
    WCHAR name[64];
    if (hwnd && (GetAncestor(hwnd, GA_ROOT) != GetForegroundWindow() ||
                 !GetClassNameW(hwnd, name, 64) || lstrcmpW(name, L"BloodUiWindowClass") != 0)) hwnd = NULL;
    if (!hwnd) edge_count = 0;
    if (key_owner != hwnd) {
        if (key_owner) RemoveWindowSubclass(key_owner, key_proc, 2);
        key_owner = NULL;
        edge_count = 0;
        if (hwnd && SetWindowSubclass(hwnd, key_proc, 2, 0)) key_owner = hwnd;
    }
    return !enable || key_owner != NULL;
}
