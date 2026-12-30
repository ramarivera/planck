// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
#define WIN32_LEAN_AND_MEAN
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <windows.h>
#include <commctrl.h>
#include <stdint.h>
#include <string.h>

extern void *ui_win_hwnd_for_host(uint64_t host);

static HWND owner;
static double x, y;

// Where a mouse that reports places was last, in the desktop's pixels, while the pointer is held.
static double place_x, place_y;
static int placed;

// The window while the user is in it. The launcher or the stream's can have the keyboard.
static HWND front_window(uint64_t host) {
    HWND hwnd = (HWND)ui_win_hwnd_for_host(host);
    return hwnd && hwnd == GetFocus() && GetAncestor(hwnd, GA_ROOT) == GetForegroundWindow() ? hwnd : NULL;
}

uint32_t planck_gui_cursor_dpi(uint64_t host) {
    HWND hwnd = front_window(host);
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

    HWND hwnd = cursor_owner ? cursor_owner : front_window(host);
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

// One pixel keeps the cursor still while the raw motion goes on.
static int clip_at(POINT at) {
    RECT one = {at.x, at.y, at.x + 1, at.y + 1};
    return ClipCursor(&one) != 0;
}

// A place along one side of the screen in the desktop's pixels, with their fractions.
static double pixel(LONG at, int origin, int size) { return origin + at / 65536.0 * size; }

// A virtual machine, a remote desktop and some tablets report places. What lies between two of
// them is the motion, and the first one of a hold is none. Windows counts 65536 along each side
// of the main screen, or of the whole desktop. Go adds those up as they come, so there a camera
// turns many times too far, and further up than across. Here they become pixels first.
static void raw_move(const RAWMOUSE *m) {
    if (m->usFlags & MOUSE_MOVE_ABSOLUTE) {
        int all = (m->usFlags & MOUSE_VIRTUAL_DESKTOP) != 0;
        double px = pixel(m->lLastX, all ? GetSystemMetrics(SM_XVIRTUALSCREEN) : 0,
                          GetSystemMetrics(all ? SM_CXVIRTUALSCREEN : SM_CXSCREEN));
        double py = pixel(m->lLastY, all ? GetSystemMetrics(SM_YVIRTUALSCREEN) : 0,
                          GetSystemMetrics(all ? SM_CYVIRTUALSCREEN : SM_CYSCREEN));
        if (placed) {
            x += px - place_x;
            y += py - place_y;
        }
        place_x = px;
        place_y = py;
        placed = 1;
    } else if (m->lLastX || m->lLastY) {
        placed = 0;
        x += m->lLastX;
        y += m->lLastY;
    }
}

static LRESULT CALLBACK pointer_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                     UINT_PTR id, DWORD_PTR data) {
    (void)id; (void)data;
    if (msg == WM_INPUT && GET_RAWINPUT_CODE_WPARAM(wp) == RIM_INPUT) {
        RAWINPUT raw;
        UINT len = sizeof(raw);
        if (GetRawInputData((HRAWINPUT)lp, RID_INPUT, &raw, &len, sizeof(RAWINPUTHEADER)) == sizeof(raw)
            && raw.header.dwType == RIM_TYPEMOUSE) raw_move(&raw.data.mouse);
    } else if (msg == WM_KILLFOCUS || msg == WM_NCDESTROY) {
        release_mouse();
    } else if (msg == WM_SETCURSOR && LOWORD(lp) == HTCLIENT) {
        SetCursor(NULL);
        return TRUE;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

int32_t planck_gui_pointer(uint64_t host, int32_t enable, double *dx, double *dy) {
    HWND hwnd = enable ? front_window(host) : NULL;
    if (!hwnd) {
        release_mouse();
        return 0;
    }
    release_cursor();
    if (owner != hwnd) {
        release_mouse();
        POINT at;
        if (!GetCursorPos(&at)) return 0;
        RAWINPUTDEVICE device = {1, 2, 0, hwnd};
        if (!SetWindowSubclass(hwnd, pointer_proc, 1, 0)) return 0;
        owner = hwnd;
        if (!RegisterRawInputDevices(&device, 1, sizeof(device)) || !clip_at(at)) {
            release_mouse();
            return 0;
        }
        x = y = 0;
        placed = 0;
        SetCursor(NULL);
    }
    *dx = x; *dy = y;
    x = y = 0;
    return 1;
}

int32_t planck_gui_pointer_place(uint64_t host, double vw, double vh, double px, double py) {
    HWND hwnd = front_window(host);
    RECT client;
    if (!hwnd || !(px >= 0 && py >= 0 && px <= vw && py <= vh && vw > 0 && vh > 0) ||
        !GetClientRect(hwnd, &client) || IsRectEmpty(&client)) return 0;
    // The picture's far edge is one past its last pixel.
    POINT at = {(LONG)(px * client.right / vw), (LONG)(py * client.bottom / vh)};
    if (at.x >= client.right) at.x = client.right - 1;
    if (at.y >= client.bottom) at.y = client.bottom - 1;
    if (!ClientToScreen(hwnd, &at)) return 0;
    // The clip moves first, or it would take the cursor back.
    if (owner == hwnd && !clip_at(at)) return 0;
    return SetCursorPos(at.x, at.y) != 0;
}

static SRWLOCK edge_mu = SRWLOCK_INIT;
#define EDGE_LOCK() AcquireSRWLockExclusive(&edge_mu)
#define EDGE_UNLOCK() ReleaseSRWLockExclusive(&edge_mu)
#include "window_keys.h"

static uint64_t edge_time_ns(void) {
    LARGE_INTEGER ticks, hz;
    if (!QueryPerformanceFrequency(&hz) || hz.QuadPart <= 0 || !QueryPerformanceCounter(&ticks)) return 0;
    uint64_t t = (uint64_t)ticks.QuadPart, f = (uint64_t)hz.QuadPart;
    return t / f * 1000000000ULL + t % f * 1000000000ULL / f;
}

extern float blood_ui_ui_scale(uint64_t host);

static HWND key_owner;
static uint64_t key_host;

static int32_t to_sixteenths(int pixels) {
    // As the toolkit places the left button's clicks.
    float ui = blood_ui_ui_scale(key_host);
    UINT dpi = GetDpiForWindow(key_owner);
    double scale = (dpi ? dpi : 96) / 96.0 * (ui > 0 ? ui : 1);
    double v = pixels / (scale < 0.5 ? 0.5 : scale) * 16;
    return (int32_t)(v < 0 ? v - 0.5 : v + 0.5);
}

static int button_message(UINT msg, WPARAM wp, int *down) {
    *down = msg == WM_RBUTTONDOWN || msg == WM_MBUTTONDOWN || msg == WM_XBUTTONDOWN;
    switch (msg) {
    case WM_RBUTTONDOWN: case WM_RBUTTONUP: return 2;
    case WM_MBUTTONDOWN: case WM_MBUTTONUP: return 3;
    case WM_XBUTTONDOWN: case WM_XBUTTONUP: return HIWORD(wp) == XBUTTON1 ? 4 : HIWORD(wp) == XBUTTON2 ? 5 : 0;
    }
    return 0;
}

static LRESULT CALLBACK key_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                 UINT_PTR id, DWORD_PTR data) {
    (void)data;
    const WPARAM others = MK_RBUTTON | MK_MBUTTON | MK_XBUTTON1 | MK_XBUTTON2;
    int down, button = button_message(msg, wp, &down);
    if (msg == WM_KILLFOCUS || msg == WM_NCDESTROY) {
        drop_edges();
        if (edge_mode) edge_mode = 2;
        if (msg == WM_NCDESTROY) {
            RemoveWindowSubclass(hwnd, key_proc, id);
            key_owner = NULL;
        }
    } else if (hwnd == GetFocus() && GetAncestor(hwnd, GA_ROOT) == GetForegroundWindow()) {
        if (button) {
            // Hear the release wherever the pointer goes, as the toolkit does for the left button.
            if (down) SetCapture(hwnd);
            else if (!(wp & (others | MK_LBUTTON)) && GetCapture() == hwnd) ReleaseCapture();
            button_edge((uint32_t)button, down, to_sixteenths((short)LOWORD(lp)), to_sixteenths((short)HIWORD(lp)));
        } else if (edge_mode == 1 && (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN || msg == WM_KEYUP || msg == WM_SYSKEYUP)) {
            int pressed = msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN;
            if (!pressed || !(lp & (1L << 30))) {
                // Set-1 scan code and E0 flag, with VK only for scanless keys.
                window_edge((((uint32_t)lp >> 16) & 0x1ffu) | (((uint32_t)wp & 255u) << 16), pressed);
            }
        }
    }
    // Windows turns an unhandled side button into a Back or Forward command of this PC.
    if (msg == WM_XBUTTONDOWN || msg == WM_XBUTTONUP) return TRUE;
    LRESULT result = DefSubclassProc(hwnd, msg, wp, lp);
    // The toolkit lets go of the mouse with the left button, whatever else is down.
    if (msg == WM_LBUTTONUP && (wp & others) && hwnd == GetFocus()) SetCapture(hwnd);
    return result;
}

int32_t planck_gui_keys_enable(uint64_t host, int32_t mode) {
    const int32_t asked = mode;
    HWND hwnd = mode > 0 ? (HWND)ui_win_hwnd_for_host(host) : NULL;
    if (mode == 1 && hwnd && (hwnd != GetFocus() || GetAncestor(hwnd, GA_ROOT) != GetForegroundWindow())) mode = 2;
    if (key_owner != hwnd) {
        if (key_owner) {
            RemoveWindowSubclass(key_owner, key_proc, 2);
            // Nothing else ends a capture taken for one of our buttons.
            if (GetCapture() == key_owner && GetKeyState(VK_LBUTTON) >= 0) ReleaseCapture();
        }
        key_owner = NULL;
        drop_edges();
        if (hwnd && SetWindowSubclass(hwnd, key_proc, 2, 0)) key_owner = hwnd;
    }
    if (!key_owner) mode = 0;
    if (!mode) drop_edges();
    edge_mode = mode;
    key_host = host;
    return asked <= 0 || mode == asked;
}

// The buttons down now, as 1 << planck.input.Button. These states are of the
// physical buttons, and the messages of the ones the user swapped them for.
int32_t planck_gui_buttons_down(uint64_t host) {
    (void)host;
    int swap = GetSystemMetrics(SM_SWAPBUTTON) != 0;
    const int keys[] = {swap ? VK_RBUTTON : VK_LBUTTON, swap ? VK_LBUTTON : VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2};
    int32_t held = 0;
    for (int i = 0; i < 5; i++) {
        if (GetAsyncKeyState(keys[i]) & 0x8000) held |= 2 << i;
    }
    return held;
}

#include "syskeys_win.h"
