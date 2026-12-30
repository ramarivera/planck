// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// Immersive mode on Linux, included in the pinned window shell. On Wayland the
// compositor's shortcuts inhibitor passes its shortcuts to our surface. On X11
// a keyboard grab keeps them from the window manager. Either way the window
// reads the keys as it always does.
#pragma once
#include <pthread.h>
#include <stdatomic.h>
#include "keyboard-shortcuts-inhibit.h"
#include "syskeys.h"

static struct {
    LinuxShell *owner;
    struct zwp_keyboard_shortcuts_inhibit_manager_v1 *manager;
    struct zwp_keyboard_shortcuts_inhibitor_v1 *inhibitor;
    bool grabbed, watching;
    // The guard thread's. It lets go of an X11 grab once the GUI hangs, as the
    // server would leave the desktop without a keyboard.
    pthread_t guard;
    pthread_mutex_t mu;
    pthread_cond_t wake;
    bool stop, freed;
    uint64_t alive_ns;
} inhibit = { .mu = PTHREAD_MUTEX_INITIALIZER, .wake = PTHREAD_COND_INITIALIZER };

static void *inhibit_guard(void *connection) {
    xcb_connection_t *xcb = connection;
    pthread_mutex_lock(&inhibit.mu);
    while (!inhibit.stop) {
        if (!inhibit.freed && mono_ns() - inhibit.alive_ns > SYS_HANG_NS) {
            inhibit.freed = true;
            xcb_ungrab_keyboard(xcb, XCB_CURRENT_TIME);
            xcb_flush(xcb);
        }
        struct timespec until;
        clock_gettime(CLOCK_REALTIME, &until);
        until.tv_nsec += 200000000;
        if (until.tv_nsec >= 1000000000) { until.tv_sec++; until.tv_nsec -= 1000000000; }
        pthread_cond_timedwait(&inhibit.wake, &inhibit.mu, &until);
    }
    pthread_mutex_unlock(&inhibit.mu);
    return NULL;
}

static bool grab_keyboard(LinuxShell *s) {
    // owner_events: our window gets its keys as ever.
    xcb_grab_keyboard_reply_t *r = xcb_grab_keyboard_reply(s->xcb,
        xcb_grab_keyboard(s->xcb, 1, s->xwin, XCB_CURRENT_TIME, XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC), NULL);
    bool ok = r && r->status == XCB_GRAB_STATUS_SUCCESS;
    free(r);
    return ok;
}

static void inhibit_end(void) {
    if (inhibit.watching) {
        pthread_mutex_lock(&inhibit.mu);
        inhibit.stop = true;
        pthread_cond_signal(&inhibit.wake);
        pthread_mutex_unlock(&inhibit.mu);
        pthread_join(inhibit.guard, NULL);
        inhibit.watching = false;
    }
    if (inhibit.grabbed) {
        xcb_ungrab_keyboard(inhibit.owner->xcb, XCB_CURRENT_TIME);
        xcb_flush(inhibit.owner->xcb);
        inhibit.grabbed = false;
    }
    if (inhibit.inhibitor) zwp_keyboard_shortcuts_inhibitor_v1_destroy(inhibit.inhibitor);
    if (inhibit.manager) zwp_keyboard_shortcuts_inhibit_manager_v1_destroy(inhibit.manager);
    if ((inhibit.inhibitor || inhibit.manager) && inhibit.owner->wl_dpy) wl_display_flush(inhibit.owner->wl_dpy);
    inhibit.inhibitor = NULL;
    inhibit.manager = NULL;
    inhibit.owner = NULL;
}

static void inhibit_global(void *data, struct wl_registry *registry, uint32_t name, const char *iface, uint32_t version) {
    (void)data; (void)version;
    if (!strcmp(iface, zwp_keyboard_shortcuts_inhibit_manager_v1_interface.name) && !inhibit.manager)
        inhibit.manager = wl_registry_bind(registry, name, &zwp_keyboard_shortcuts_inhibit_manager_v1_interface, 1);
}
static void inhibit_global_gone(void *data, struct wl_registry *registry, uint32_t name) {
    (void)data; (void)registry; (void)name;
}

static int32_t inhibit_wayland(LinuxShell *s) {
    static const struct wl_registry_listener globals = {inhibit_global, inhibit_global_gone};
    struct wl_registry *reg = wl_display_get_registry(s->wl_dpy);
    if (!reg) return SYS_FAILED;
    wl_registry_add_listener(reg, &globals, NULL);
    int rc = wl_display_roundtrip(s->wl_dpy);
    wl_registry_destroy(reg);
    if (rc < 0) return SYS_FAILED;
    // The roundtrip dispatches the seat too, and a keyboard can go in it.
    if (!inhibit.manager || !s->wl_kbd || !s->wl_seat || !s->wl_surf) return SYS_NO_PROTOCOL;
    inhibit.inhibitor = zwp_keyboard_shortcuts_inhibit_manager_v1_inhibit_shortcuts(inhibit.manager, s->wl_surf, s->wl_seat);
    wl_display_flush(s->wl_dpy);
    return inhibit.inhibitor ? SYS_ON : SYS_FAILED;
}

static int32_t inhibit_x11(LinuxShell *s) {
    if (!grab_keyboard(s)) return SYS_TAKEN;
    inhibit.grabbed = true;
    inhibit.stop = inhibit.freed = false;
    inhibit.alive_ns = mono_ns();
    // No grab without the guard.
    if (pthread_create(&inhibit.guard, NULL, inhibit_guard, s->xcb)) return SYS_FAILED;
    inhibit.watching = true;
    return SYS_ON;
}

// A window manager's Alt+Tab moves the focus while it holds the keyboard, and a
// click can while we do. The toolkit skips that notice, so without this the
// viewer would keep our grab, and any key or button the host still holds.
static void focus_x11_event(LinuxShell *s, const xcb_generic_event_t *ev) {
    uint8_t type = ev->response_type & 0x7Fu;
    if (s->no_key || (type != XCB_FOCUS_OUT && type != XCB_FOCUS_IN)) return;
    const xcb_focus_in_event_t *f = (const xcb_focus_in_event_t *)ev;
    if (f->event != s->xwin || f->mode != XCB_NOTIFY_MODE_WHILE_GRABBED ||
        f->detail == XCB_NOTIFY_DETAIL_POINTER || f->detail == XCB_NOTIFY_DETAIL_INFERIOR) return;
    if (type == XCB_FOCUS_OUT && s == inhibit.owner) inhibit_end();
    set_focus(s, type == XCB_FOCUS_IN);
}

// X11 repeats a held key as a release and a press at the same instant. Hold each
// release until the next event shows it isn't one of those, or the host and the
// local chords would take a held key for many.
static struct { bool waiting; xcb_keycode_t key; xcb_timestamp_t at; } x11_up;

static void x11_key_up(const xcb_key_release_event_t *e) {
    x11_up.waiting = true;
    x11_up.key = e->detail;
    x11_up.at = e->time;
}

// Before each event, and with none once the queue is empty.
static void x11_settle_key_up(LinuxShell *s, const xcb_generic_event_t *ev) {
    if (!x11_up.waiting) return;
    x11_up.waiting = false;
    const xcb_key_press_event_t *k = (const xcb_key_press_event_t *)ev;
    if (ev && (ev->response_type & 0x7Fu) == XCB_KEY_PRESS && k->detail == x11_up.key && k->time == x11_up.at) return;
    ui_linux_push(s, (HostEvent){ .kind = UI_EV_KEY_UP, .b = (int32_t)x11_up.key - 8, .t_ns = mono_ns() });
}

// The usage of what the queued key types in the active layout, or 0.
int32_t planck_gui_key_layout(uint64_t host, uint32_t code) {
    BORROW_SHELL(s, host);
    if (!s || !s->xkb_map || !s->xkb_st || code > 0xffff) return 0;
    const xkb_keysym_t *syms;
    xkb_layout_index_t group = xkb_state_key_get_layout(s->xkb_st, code + 8);
    if (xkb_keymap_key_get_syms_by_level(s->xkb_map, code + 8, group, 0, &syms) != 1) return 0;
    return usage_of_char(xkb_keysym_to_utf32(syms[0]));
}

// Whether the toolkit leaves its own Ctrl+Q, F11 and Ctrl+Super+F alone. The
// host has them in immersive mode, as in Go, and Settings while it records.
static bool planck_keys_kept(const LinuxShell *s) {
    return keys_recorded || (inhibit.owner == s && s->focused);
}

int32_t planck_gui_system_keys(uint64_t host, int32_t on) {
    BORROW_SHELL(s, host);
    if (!on || !s || s->dead || !s->focused || (inhibit.owner && inhibit.owner != s)) {
        inhibit_end();
        return SYS_OFF; // the GUI hears of a lost focus a moment later
    }
    if (!inhibit.owner) {
        inhibit.owner = s;
        int32_t result = s->xcb ? inhibit_x11(s) : s->wl_dpy ? inhibit_wayland(s) : SYS_FAILED;
        if (result != SYS_ON) inhibit_end();
        return result;
    }
    if (!inhibit.watching) return SYS_ON;
    pthread_mutex_lock(&inhibit.mu);
    bool freed = inhibit.freed;
    inhibit.alive_ns = mono_ns();
    pthread_mutex_unlock(&inhibit.mu);
    if (!freed) return SYS_ON;
    if (!grab_keyboard(s)) {
        inhibit_end();
        return SYS_TAKEN;
    }
    pthread_mutex_lock(&inhibit.mu);
    inhibit.freed = false;
    pthread_mutex_unlock(&inhibit.mu);
    return SYS_AGAIN;
}
