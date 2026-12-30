// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// Included in the pinned Linux window shell. Lends the Wayland window to the
// picture under it (decode_vaapi/wayland_video.c), which its stream draws on a
// thread of its own. Only the GUI thread touches the window. The other leaves
// word here and wakes it.
#include "wayland_window.h"

typedef struct {
    PlanckWaylandWindow window;
    uint64_t host;
    _Atomic uint64_t size; // width << 32 | height
    atomic_bool clear;     // the picture's side wants to be seen through the window
    atomic_uint asked;     // how often it said so
    unsigned done;
    bool can;
} PlanckLent;

static PlanckLent planck_lent[UI_MAX_WINDOWS];

static PlanckLent *planck_lent_for(uint64_t host) {
    uint32_t slot;
    return ui_host_table_decode(host, &slot) ? &planck_lent[slot] : NULL;
}

static bool planck_window_size(void *shell, int32_t *w, int32_t *h) {
    PlanckLent *l = shell;
    BORROW_SHELL(s, l->host);
    if (!s || atomic_load_explicit(&s->dead, memory_order_acquire)) return false;
    uint64_t size = atomic_load(&l->size);
    *w = (int32_t)(size >> 32);
    *h = (int32_t)(uint32_t)size;
    return true;
}

static bool planck_window_see_through(void *shell, bool on) {
    PlanckLent *l = shell;
    if (on && !l->can) return false;
    atomic_store(&l->clear, on);
    atomic_fetch_add(&l->asked, 1);
    BORROW_SHELL(s, l->host);
    if (s) signal_wake(s);
    return true;
}

// Between two events, on the GUI thread.
static void planck_video_poll(LinuxShell *s, uint64_t host) {
    PlanckLent *l = planck_lent_for(host);
    if (!l || l->host != host) return;
    uint32_t w = (uint32_t)lroundf((float)s->w_pt * ui_scale_of(s)), h = (uint32_t)lroundf((float)s->h_pt * ui_scale_of(s));
    atomic_store(&l->size, (uint64_t)w << 32 | h);
    unsigned asked = atomic_load(&l->asked);
    if (asked == l->done) return;
    l->done = asked;
    // The next frame carries the change and the picture's place in the window.
    if (s->gpu && ui_gpu_see_through(s->gpu, atomic_load(&l->clear))) ui_linux_request_repaint(s);
}

// 0 when the window is not on Wayland: X11 can't blend one window over another.
uint64_t planck_gui_video_hwnd(uint64_t host) {
    BORROW_SHELL(s, host);
    PlanckLent *l = planck_lent_for(host);
    if (!s || !l || s->kind != UI_SURFACE_WAYLAND || !s->wl_surf) return 0;
    if (l->host != host) {
        atomic_store(&l->clear, false);
        atomic_store(&l->asked, 0);
        l->done = 0;
        l->host = host;
        l->window = (PlanckWaylandWindow){.display = s->wl_dpy, .surface = s->wl_surf, .shell = l,
            .size = planck_window_size, .see_through = planck_window_see_through};
        // Asking for what it is anyway says whether it could be otherwise.
        l->can = s->gpu && ui_gpu_see_through(s->gpu, false);
    }
    planck_video_poll(s, host);
    return (uint64_t)(uintptr_t)&l->window;
}
