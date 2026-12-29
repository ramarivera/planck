// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
#define WIN32_LEAN_AND_MEAN
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <windows.h>
#include <commctrl.h>
#include <stdint.h>
#include <string.h>

static HWND owner;
static double x, y;

// host_handle is opaque. Use the same focused Blood window as the key hook.
static HWND cursor_window(void) {
    HWND hwnd = GetFocus();
    WCHAR name[64];
    if (!hwnd || GetAncestor(hwnd, GA_ROOT) != GetForegroundWindow() ||
        !GetClassNameW(hwnd, name, 64) || lstrcmpW(name, L"BloodUiWindowClass") != 0)
        return NULL;
    return hwnd;
}

uint32_t planck_gui_cursor_dpi(uint64_t host) {
    (void)host;
    HWND hwnd = cursor_window();
    UINT dpi = hwnd ? GetDpiForWindow(hwnd) : 0;
    return dpi ? dpi : 96;
}

static HCURSOR make_cursor(uint32_t w, uint32_t h, uint32_t hx, uint32_t hy,
                           const uint8_t *bgra) {
    BITMAPINFO info = {0};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = (LONG)w;
    info.bmiHeader.biHeight = -(LONG)h;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void *bits = NULL;
    HBITMAP color = CreateDIBSection(NULL, &info, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!color) return NULL;
    HCURSOR result = NULL;
    if (bits) {
        memcpy(bits, bgra, 4 * w * h);
        // Windows falls back to the AND mask when every alpha byte is zero.
        // CreateBitmap expects WORD-aligned rows, high bit first.
        uint32_t stride = ((w + 15) / 16) * 2;
        uint8_t mask[512 * 64];
        memset(mask, 0, stride * h);
        for (uint32_t row = 0; row < h; ++row) {
            for (uint32_t col = 0; col < w; ++col) {
                if (!bgra[4 * (row * w + col) + 3])
                    mask[row * stride + col / 8] |= 0x80u >> (col % 8);
            }
        }
        ICONINFO icon = {0};
        icon.xHotspot = hx;
        icon.yHotspot = hy;
        icon.hbmColor = color;
        icon.hbmMask = CreateBitmap(w, h, 1, 1, mask);
        if (icon.hbmMask) {
            result = (HCURSOR)CreateIconIndirect(&icon);
            DeleteObject(icon.hbmMask);
        }
    }
    DeleteObject(color);
    return result;
}

// A hooked window with a NULL shape means mode 1. Only shape is owned.
static HWND cursor_owner;
static HCURSOR shape, local_cursor;
static uint64_t shape_revision;

static int in_client(HWND hwnd) {
    RECT bounds;
    POINT pt;
    return hwnd == GetFocus() && GetAncestor(hwnd, GA_ROOT) == GetForegroundWindow() &&
           GetCursorPos(&pt) && WindowFromPoint(pt) == hwnd &&
           ScreenToClient(hwnd, &pt) && GetClientRect(hwnd, &bounds) && PtInRect(&bounds, pt);
}

static LRESULT CALLBACK cursor_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                    UINT_PTR id, DWORD_PTR data);

static void release_cursor(void) {
    if (!cursor_owner) return;
    RemoveWindowSubclass(cursor_owner, cursor_proc, 3);
    cursor_owner = NULL;
    if (GetCursor() == shape) SetCursor(local_cursor);
    if (shape) DestroyIcon((HICON)shape);
    shape = local_cursor = NULL;
    shape_revision = 0;
}

static LRESULT CALLBACK cursor_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                    UINT_PTR id, DWORD_PTR data) {
    (void)id; (void)data;
    if (hwnd == cursor_owner) {
        if (msg == WM_SETCURSOR) {
            if ((HWND)wp == hwnd && LOWORD(lp) == HTCLIENT && in_client(hwnd)) {
                if (GetCursor() != shape) SetCursor(shape);
                return TRUE;
            }
            release_cursor();
        } else if (msg == WM_KILLFOCUS || msg == WM_NCDESTROY ||
                   (msg == WM_ACTIVATE && LOWORD(wp) == WA_INACTIVE) ||
                   msg == WM_MOUSELEAVE ||
                   (msg == WM_MOUSEMOVE && GetCapture() == hwnd && !in_client(hwnd))) {
            release_cursor();
        }
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

int32_t planck_gui_cursor(uint64_t host, int32_t mode, uint64_t revision,
                          uint32_t width, uint32_t height, uint32_t hot_x, uint32_t hot_y,
                          const uint8_t *bgra, uint64_t count) {
    (void)host;
    if (!mode) {
        release_cursor();
        return 1;
    }
    if (owner || (mode != 1 && mode != 2) ||
        (mode == 2 && (!bgra || !width || width > 512 || !height || height > 512 ||
                       count != 4 * width * height || hot_x >= width || hot_y >= height)))
        goto fail;

    if (cursor_owner && ((mode == 1 && !shape) ||
                         (mode == 2 && shape && revision == shape_revision))) {
        if (GetCursor() == shape) return 1;
        if (!in_client(cursor_owner)) goto fail;
        SetCursor(shape);
        return 1;
    }

    HWND hwnd = cursor_owner ? cursor_owner : cursor_window();
    if (!hwnd || !in_client(hwnd)) goto fail;
    HCURSOR next = NULL;
    if (mode == 2) {
        next = make_cursor(width, height, hot_x, hot_y, bgra);
        if (!next) goto fail;
    }
    if (!cursor_owner) {
        TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, hwnd, 0};
        if (!TrackMouseEvent(&track) || !SetWindowSubclass(hwnd, cursor_proc, 3, 0)) {
            if (next) DestroyIcon((HICON)next);
            goto fail;
        }
        cursor_owner = hwnd;
        local_cursor = GetCursor();
        if (!local_cursor) local_cursor = LoadCursor(NULL, IDC_ARROW);
    }
    HCURSOR old = shape;
    shape = next;
    shape_revision = revision;
    SetCursor(shape);
    if (old) DestroyIcon((HICON)old);
    return 1;

fail:
    release_cursor();
    return 0;
}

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
    release_cursor();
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
