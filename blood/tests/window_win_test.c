// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// Standalone: clang -std=c11 -Wall -Wextra -Werror window_win_test.c -luser32
// Every window call is a stand-in. No window is made, moved or brought to the front.
#define WIN32_LEAN_AND_MEAN
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "line %d failed: %s\n", __LINE__, #x); exit(1); \
} } while (0)

static HWND stream = (HWND)(uintptr_t)90, launcher = (HWND)(uintptr_t)80, minimized, front;
static RECT boxes[2] = { { 0, 0, 200, 100 }, { -1900, 50, -1500, 350 } };
static int restored, refuse;

void *ui_win_hwnd_for_host(uint64_t host) { return host == 9 ? stream : host == 8 ? launcher : NULL; }
static BOOL box(HWND w, RECT *r) { *r = boxes[w == launcher]; return TRUE; }
static BOOL put(HWND w, int x, int y, UINT flags) {
    CHECK(w == stream && flags == (SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE));
    OffsetRect(&boxes[0], x - boxes[0].left, y - boxes[0].top);
    return TRUE;
}
static BOOL show(HWND w, int how) { CHECK(w == minimized && how == SW_RESTORE); minimized = NULL; restored++; return TRUE; }
static BOOL forward(HWND w) { if (refuse) return FALSE; front = w; return TRUE; }

#define GetWindowRect(w, r) box(w, r)
#define SetWindowPos(w, z, x, y, cx, cy, f) put(w, x, y, f)
#define IsIconic(w) ((w) == minimized)
#define ShowWindow(w, h) show(w, h)
#define SetForegroundWindow(w) forward(w)
#include "../cmd/planck_gui/window_win.c"

int main(void) {
    CHECK(planck_gui_window_place(9, 8) == 1);
    CHECK(boxes[0].left == -1800 && boxes[0].top == 150 && boxes[0].right == -1600);
    // A larger one keeps its corner on the launcher, and so on its screen.
    boxes[0] = (RECT){ 0, 0, 600, 200 };
    CHECK(planck_gui_window_place(9, 8) == 1 && boxes[0].left == -1900 && boxes[0].top == 100);
    minimized = launcher;
    CHECK(planck_gui_window_place(9, 8) == 0 && planck_gui_window_place(9, 7) == 0 && planck_gui_window_place(7, 8) == 0);

    minimized = stream;
    CHECK(planck_gui_window_raise(9, 8) == 1 && restored == 1 && front == stream);
    front = NULL;
    CHECK(planck_gui_window_raise(9, 8) == 1 && restored == 1 && front == stream);
    refuse = 1;
    CHECK(planck_gui_window_raise(9, 8) == 0 && planck_gui_window_raise(7, 8) == 0);
    CHECK(!planck_gui_window_moving(9) && !planck_gui_window_unshown(9));
    puts("window: ok");
    return 0;
}
