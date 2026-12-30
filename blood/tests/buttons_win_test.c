// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// Standalone: clang -std=c11 -Wall -Wextra -Werror -Wno-unused-parameter buttons_win_test.c -luser32 -lcomctl32 -lgdi32
// Synthetic messages to the viewer's own procedure. No window, hook or cursor.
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

static HWND viewer = (HWND)(uintptr_t)1234, focus, front, capture;
static UINT screen_dpi = 96;
static float ui_scale = 1;
static int subclasses, passed, swapped;
static SHORT physical[256];

void *ui_win_hwnd_for_host(uint64_t host) { return host == 9 ? viewer : NULL; }
float blood_ui_ui_scale(uint64_t host) { CHECK(host == 9); return ui_scale; }

static POINT mouse;
static RECT clip;
static int clipped, raw_on, client_x = 100, client_y = 50;

// As Windows does, a clip takes the cursor into itself and keeps it there.
static BOOL move_to(LONG x, LONG y) {
    if (clipped) {
        x = x < clip.left ? clip.left : x >= clip.right ? clip.right - 1 : x;
        y = y < clip.top ? clip.top : y >= clip.bottom ? clip.bottom - 1 : y;
    }
    mouse = (POINT){x, y};
    return TRUE;
}
static BOOL clip_to(const RECT *r) {
    clipped = r != NULL;
    if (r) clip = *r;
    return move_to(mouse.x, mouse.y);
}

static BOOL let_go(void) { capture = NULL; return TRUE; }

// The toolkit's own procedure takes the capture for the left button alone.
static LRESULT toolkit(UINT msg) {
    passed++;
    if (msg == WM_LBUTTONDOWN) capture = viewer;
    if (msg == WM_LBUTTONUP) capture = NULL;
    return 0;
}

#define GetFocus() focus
#define GetForegroundWindow() front
#define GetAncestor(h, f) (h)
#define GetDpiForWindow(h) screen_dpi
#define SetCapture(h) (capture = (h))
#define GetCapture() capture
#define ReleaseCapture() let_go()
#define GetAsyncKeyState(k) physical[k]
#define GetKeyState(k) physical[k]
#undef GetSystemMetrics
// A main screen of 1920 by 1080 with a second one of 1920 by 1080 to its left.
static int metric(int m) {
    switch (m) {
    case SM_SWAPBUTTON: return swapped;
    case SM_CXSCREEN: return 1920;
    case SM_CYSCREEN: case SM_CYVIRTUALSCREEN: return 1080;
    case SM_XVIRTUALSCREEN: return -1920;
    case SM_CXVIRTUALSCREEN: return 3840;
    default: return 0;
    }
}
#define GetSystemMetrics(m) metric(m)
#define SetWindowSubclass(h, f, i, d) ((void)(f), subclasses++, TRUE)
#define RemoveWindowSubclass(h, f, i) ((void)(f), subclasses--, TRUE)
#define DefSubclassProc(h, m, w, l) toolkit(m)
#define GetCursorPos(p) (*(p) = mouse, TRUE)
#define SetCursorPos(x, y) move_to(x, y)
#define ClipCursor(r) clip_to(r)
#define SetCursor(c) ((HCURSOR)NULL)
#define GetClientRect(h, r) (*(r) = (RECT){0, 0, 1200, 800}, TRUE)
#define ClientToScreen(h, p) ((p)->x += client_x, (p)->y += client_y, TRUE)
static UINT raw_input(RAWINPUT *to);
#define GetRawInputData(h, c, d, n, s) ((void)(n), raw_input(d))
#define RegisterRawInputDevices(d, n, s) (raw_on = !((d)->dwFlags & RIDEV_REMOVE), TRUE)
#include "../cmd/planck_gui/pointer_win.c"

static LRESULT post(UINT msg, WPARAM wp, int px, int py) {
    return key_proc(viewer, msg, wp, MAKELPARAM(px, py), 2, 0);
}

static RAWINPUT report;
static UINT raw_input(RAWINPUT *to) { *to = report; return sizeof(report); }

// One report of the mouse, and the motion that comes of it.
static int moved(USHORT flags, LONG rx, LONG ry, double want_x, double want_y) {
    double dx = 0, dy = 0;
    report.header.dwType = RIM_TYPEMOUSE;
    report.data.mouse.usFlags = flags;
    report.data.mouse.lLastX = rx;
    report.data.mouse.lLastY = ry;
    pointer_proc(viewer, WM_INPUT, RIM_INPUT, 0, 1, 0);
    return planck_gui_pointer(9, 1, &dx, &dy) == 1 && dx == want_x && dy == want_y;
}

static int32_t at_x, at_y;
static uint32_t next(void) {
    uint32_t code;
    return planck_gui_keys_read(UINT64_MAX, &code, &at_x, &at_y) == 1 ? code : 0;
}

int main(void) {
    static const struct { UINT down, up; WORD x; uint32_t button; WPARAM held; } all[] = {
        { WM_RBUTTONDOWN, WM_RBUTTONUP, 0, 2, MK_RBUTTON },
        { WM_MBUTTONDOWN, WM_MBUTTONUP, 0, 3, MK_MBUTTON },
        { WM_XBUTTONDOWN, WM_XBUTTONUP, XBUTTON1, 4, MK_XBUTTON1 },
        { WM_XBUTTONDOWN, WM_XBUTTONUP, XBUTTON2, 5, MK_XBUTTON2 },
    };
    // With the launcher in front, the stream's window takes no keys, pointer or cursor.
    focus = front = (HWND)(uintptr_t)99;
    double dx, dy;
    CHECK(planck_gui_pointer(9, 1, &dx, &dy) == 0 && planck_gui_cursor(9, 1, 1, 0, 0, 0, 0, NULL, 0) == 0);
    CHECK(planck_gui_keys_enable(9, 1) == 0 && edge_mode == 2 && planck_gui_keys_enable(9, 0) == 1 && subclasses == 0);
    CHECK(planck_gui_pointer_place(9, 600, 400, 1, 1) == 0);
    focus = front = viewer;
    // A hold keeps the cursor where it is, and takes it along when it is put elsewhere.
    mouse = (POINT){700, 300};
    CHECK(planck_gui_pointer(9, 1, &dx, &dy) == 1 && raw_on && mouse.x == 700 && mouse.y == 300);
    move_to(5, 5);
    CHECK(mouse.x == 700 && mouse.y == 300);
    CHECK(planck_gui_pointer_place(9, 600, 400, 300, 200) == 1 && mouse.x == 700 && mouse.y == 450);
    CHECK(planck_gui_pointer_place(9, 600, 400, 600, 400) == 1 && mouse.x == 1299 && mouse.y == 849);
    CHECK(planck_gui_pointer_place(9, 600, 400, 601, 0) == 0);
    CHECK(planck_gui_pointer(9, 0, &dx, &dy) == 0 && !clipped && !raw_on && subclasses == 0 && mouse.x == 1299);
    CHECK(planck_gui_pointer_place(9, 600, 400, 0, 0) == 1 && mouse.x == 100 && mouse.y == 50 && !clipped);
    // A mouse that reports places turns a camera by what lies between them, anew at each hold.
    CHECK(planck_gui_pointer(9, 1, &dx, &dy) == 1 && dx == 0 && dy == 0);
    CHECK(moved(MOUSE_MOVE_RELATIVE, 3, -4, 3, -4));
    // An eighth of the main screen is 240 pixels across and 135 up.
    CHECK(moved(MOUSE_MOVE_ABSOLUTE, 32768, 32768, 0, 0) && moved(MOUSE_MOVE_ABSOLUTE, 40960, 24576, 240, -135));
    // A remote desktop's places are of the whole desktop. A click repeats the last one.
    // It is the same place told either way: pixel 1200 of the main screen, 3120 of both.
    CHECK(moved(MOUSE_MOVE_ABSOLUTE | MOUSE_VIRTUAL_DESKTOP, 53248, 24576, 0, 0));
    CHECK(moved(MOUSE_MOVE_ABSOLUTE | MOUSE_VIRTUAL_DESKTOP, 49152, 24576, -240, 0));
    // A report without motion, as of a button, forgets nothing. Another mouse's motion does.
    CHECK(moved(MOUSE_MOVE_RELATIVE, 0, 0, 0, 0) && moved(MOUSE_MOVE_ABSOLUTE, 32768, 32768, 0, 135));
    CHECK(moved(MOUSE_MOVE_RELATIVE, 7, 0, 7, 0) && moved(MOUSE_MOVE_ABSOLUTE, 100, 100, 0, 0));
    CHECK(planck_gui_pointer(9, 0, &dx, &dy) == 0 && planck_gui_pointer(9, 1, &dx, &dy) == 1);
    CHECK(moved(MOUSE_MOVE_ABSOLUTE, 60000, 60000, 0, 0));
    // Slow movement comes in fractions of a pixel. Nothing of it is lost on the way.
    double sum = 0;
    for (int i = 1; i <= 512; i++) {
        report.data.mouse.lLastX = 60000 + i;
        pointer_proc(viewer, WM_INPUT, RIM_INPUT, 0, 1, 0);
        CHECK(planck_gui_pointer(9, 1, &dx, &dy) == 1 && dx > 0 && dx < 0.03 && dy == 0);
        sum += dx;
    }
    CHECK(sum > 14.999 && sum < 15.001);
    CHECK(planck_gui_pointer(9, 0, &dx, &dy) == 0 && subclasses == 0);
    mouse = (POINT){100, 50};
    CHECK(planck_gui_keys_enable(9, 1) == 1 && subclasses == 1);
    CHECK(planck_gui_keys_enable(9, 1) == 1 && subclasses == 1);
    for (int i = 0; i < 4; i++) {
        post(all[i].down, MAKEWPARAM(all[i].held, all[i].x), 40, 50);
        CHECK(capture == viewer);
        // Dragged off the window's top left and let go there.
        post(all[i].up, MAKEWPARAM(0, all[i].x), -3, -4);
        CHECK(!capture);
        CHECK(next() == (EDGE_BUTTON | all[i].button) && at_x == 640 && at_y == 800);
        CHECK(next() == (EDGE_BUTTON | EDGE_UP | all[i].button) && at_x == -48 && at_y == -64);
        CHECK(!next());
    }
    // No Back or Forward command of this PC, and no button we don't know.
    passed = 0;
    CHECK(post(WM_XBUTTONUP, MAKEWPARAM(0, XBUTTON1), 1, 1) == TRUE && passed == 0);
    (void)next();
    post(WM_XBUTTONDOWN, MAKEWPARAM(0, 4), 1, 1);
    CHECK(!next());

    // Same place as the toolkit's left clicks at 150% and a UI scale.
    screen_dpi = 144;
    ui_scale = 1.25f;
    post(WM_RBUTTONDOWN, MK_RBUTTON, 300, 75);
    CHECK(next() == (EDGE_BUTTON | 2) && at_x == 2560 && at_y == 640);
    post(WM_RBUTTONUP, 0, 300, 75);
    (void)next();
    screen_dpi = 96;
    ui_scale = 1;

    // The toolkit lets the mouse go with the left button. The right one is still held.
    post(WM_RBUTTONDOWN, MK_RBUTTON, 5, 5);
    post(WM_LBUTTONDOWN, MK_LBUTTON | MK_RBUTTON, 5, 5);
    post(WM_LBUTTONUP, MK_RBUTTON, 5, 5);
    CHECK(capture == viewer);
    post(WM_RBUTTONUP, 0, 5, 5);
    CHECK(!capture);
    post(WM_LBUTTONDOWN, MK_LBUTTON, 5, 5);
    post(WM_RBUTTONDOWN, MK_LBUTTON | MK_RBUTTON, 5, 5);
    post(WM_RBUTTONUP, MK_LBUTTON, 5, 5);
    CHECK(capture == viewer);
    post(WM_LBUTTONUP, 0, 5, 5);
    CHECK(!capture);
    while (next()) {}

    // Focus loss drops what is queued. The click that brings the window back counts, its keys not yet.
    post(WM_RBUTTONDOWN, MK_RBUTTON, 5, 5);
    focus = front = NULL;
    post(WM_KILLFOCUS, 0, 0, 0);
    CHECK(!next());
    post(WM_RBUTTONUP, 0, 5, 5);
    CHECK(!next());
    CHECK(planck_gui_keys_enable(9, 1) == 0);
    CHECK(planck_gui_keys_enable(9, 2) == 1 && subclasses == 1);
    focus = front = viewer;
    key_proc(viewer, WM_KEYDOWN, 'A', 0x1e0001, 2, 0);
    post(WM_RBUTTONDOWN, MK_RBUTTON, 5, 5);
    CHECK(planck_gui_keys_enable(9, 1) == 1);
    CHECK(next() == (EDGE_BUTTON | 2) && !next());
    key_proc(viewer, WM_KEYDOWN, 'A', 0x1e0001, 2, 0);
    CHECK(next() == 0x41001e && !next());

    // The menu opens with the button down: nothing holds the mouse any longer.
    CHECK(capture == viewer);
    CHECK(planck_gui_keys_enable(9, 0) == 1 && !capture && subclasses == 0);
    CHECK(planck_gui_keys_enable(1, 1) == 0 && subclasses == 0);

    // Held now, with the buttons as they are and swapped.
    CHECK(planck_gui_buttons_down(9) == 0);
    physical[VK_LBUTTON] = physical[VK_XBUTTON2] = (SHORT)0x8000;
    CHECK(planck_gui_buttons_down(9) == ((1 << 1) | (1 << 5)));
    swapped = 1;
    CHECK(planck_gui_buttons_down(9) == ((1 << 2) | (1 << 5)));
    physical[VK_LBUTTON] = 0;
    physical[VK_RBUTTON] = physical[VK_MBUTTON] = physical[VK_XBUTTON1] = (SHORT)0x8000;
    CHECK(planck_gui_buttons_down(9) == ((1 << 1) | (1 << 3) | (1 << 4) | (1 << 5)));
    puts("Windows buttons passed: pairs, capture, scale, focus, first click, swap");
    return 0;
}
