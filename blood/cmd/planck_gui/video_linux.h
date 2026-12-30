// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// Included in the pinned Linux window shell on the GUI thread. Lends the
// Wayland window to the picture under it (decode_vaapi/wayland_video.c).
#include "wayland_window.h"

static bool planck_window_size(void *shell, int32_t *w, int32_t *h) {
    LinuxShell *s = shell;
    if (atomic_load_explicit(&s->dead, memory_order_acquire) || !s->wl_surf) return false;
    *w = (int32_t)lroundf((float)s->w_pt * ui_scale_of(s));
    *h = (int32_t)lroundf((float)s->h_pt * ui_scale_of(s));
    return true;
}

static bool planck_window_see_through(void *shell, bool on) {
    LinuxShell *s = shell;
    bool ok = s->gpu && ui_gpu_see_through(s->gpu, on);
    // The next frame carries the change and the picture's place in the window.
    if (ok) ui_linux_request_repaint(s);
    return ok;
}

// 0 when the window is not on Wayland: X11 can't blend one window over another.
uint64_t planck_gui_video_hwnd(uint64_t host) {
    BORROW_SHELL(s, host);
    if (!s || s->kind != UI_SURFACE_WAYLAND || !s->wl_surf) return 0;
    static PlanckWaylandWindow window;
    window = (PlanckWaylandWindow){.display = s->wl_dpy, .surface = s->wl_surf, .shell = s,
        .size = planck_window_size, .see_through = planck_window_see_through};
    return (uint64_t)(uintptr_t)&window;
}
