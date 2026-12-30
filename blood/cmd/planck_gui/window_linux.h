// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// Included in the pinned Linux window shell on the GUI thread.
#include "xdg-activation.h"

// Only X11 lets a program choose. A Wayland compositor places every window itself.
int32_t planck_gui_window_place(uint64_t host, uint64_t over) {
    BORROW_SHELL(s, host);
    BORROW_SHELL(base, over);
    if (!s || !base || s->kind != UI_SURFACE_XCB || base->kind != UI_SURFACE_XCB || !s->xcb || !base->xcb) return 0;
    xcb_get_geometry_cookie_t ac = xcb_get_geometry(s->xcb, s->xwin);
    xcb_get_geometry_cookie_t bc = xcb_get_geometry(s->xcb, base->xwin);
    xcb_translate_coordinates_cookie_t pc = xcb_translate_coordinates(s->xcb, base->xwin, s->xroot, 0, 0);
    xcb_get_geometry_reply_t *a = xcb_get_geometry_reply(s->xcb, ac, NULL);
    xcb_get_geometry_reply_t *b = xcb_get_geometry_reply(s->xcb, bc, NULL);
    xcb_translate_coordinates_reply_t *p = xcb_translate_coordinates_reply(s->xcb, pc, NULL);
    int32_t done = a && b && p;
    if (done) {
        // The top left corner stays on the launcher, so that the window opens on its display.
        int32_t dx = (b->width - a->width) / 2, dy = (b->height - a->height) / 2;
        int32_t at[2] = { p->dst_x + (dx > 0 ? dx : 0), p->dst_y + (dy > 0 ? dy : 0) };
        xcb_configure_window(s->xcb, s->xwin, XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y, at);
        done = xcb_flush(s->xcb) > 0;
    }
    free(a);
    free(b);
    free(p);
    return done;
}

static void activation_global(void *data, struct wl_registry *registry, uint32_t name, const char *iface, uint32_t version) {
    (void)version;
    struct xdg_activation_v1 **found = data;
    if (!*found && !strcmp(iface, xdg_activation_v1_interface.name))
        *found = wl_registry_bind(registry, name, &xdg_activation_v1_interface, 1);
}
static void activation_global_gone(void *data, struct wl_registry *registry, uint32_t name) {
    (void)data; (void)registry; (void)name;
}

static struct xdg_activation_v1 *activation_of(LinuxShell *s) {
    static const struct wl_registry_listener globals = { activation_global, activation_global_gone };
    struct xdg_activation_v1 *found = NULL;
    struct wl_registry *reg = wl_display_get_registry(s->wl_dpy);
    if (!reg) return NULL;
    wl_registry_add_listener(reg, &globals, &found);
    int rc = wl_display_roundtrip(s->wl_dpy);
    wl_registry_destroy(reg);
    if (rc < 0 && found) {
        xdg_activation_v1_destroy(found);
        found = NULL;
    }
    return found;
}

// The one request under way. The compositor answers when it likes, and this thread carries the
// stream, so nothing waits for it. The launcher's own events bring the answer.
static struct {
    struct xdg_activation_token_v1 *token;
    uint64_t from, to, asked_ns;
} raising;

static void raise_answered(void *data, struct xdg_activation_token_v1 *token, const char *text) {
    (void)data;
    if (token != raising.token) return;
    xdg_activation_token_v1_destroy(token);
    raising.token = NULL;
    // By now the user may be doing something else.
    if (mono_ns() - raising.asked_ns > 2000000000uLL) return;
    BORROW_SHELL(s, raising.to);
    if (!s || s->dead || s->kind != UI_SURFACE_WAYLAND || !s->wl_surf) return;
    struct xdg_activation_v1 *mgr = activation_of(s);
    if (!mgr) return;
    if (s->wl_surf) xdg_activation_v1_activate(mgr, text, s->wl_surf);
    xdg_activation_v1_destroy(mgr);
    wl_display_flush(s->wl_dpy);
}

// The window the user acted in vouches for the other. Each has its own connection, and the
// token is made to be passed between them. The compositor may still only mark the window.
static bool raise_wayland(LinuxShell *from, uint64_t from_host, uint64_t host) {
    static const struct xdg_activation_token_v1_listener listener = { raise_answered };
    // One left by a window that is gone went with its connection.
    if (raising.token && raising.from == from_host) xdg_activation_token_v1_destroy(raising.token);
    raising.token = NULL;
    struct xdg_activation_v1 *mgr = activation_of(from);
    if (!mgr) return false;
    struct xdg_activation_token_v1 *token = xdg_activation_v1_get_activation_token(mgr);
    xdg_activation_v1_destroy(mgr);
    if (!token) return false;
    raising.token = token;
    raising.from = from_host;
    raising.to = host;
    raising.asked_ns = mono_ns();
    xdg_activation_token_v1_add_listener(token, &listener, NULL);
    WlClipState *input = wl_clip_find(from);
    if (input && input->has_serial && from->wl_seat) xdg_activation_token_v1_set_serial(token, input->last_serial, from->wl_seat);
    if (from->wl_surf) xdg_activation_token_v1_set_surface(token, from->wl_surf);
    xdg_activation_token_v1_commit(token);
    return wl_display_flush(from->wl_dpy) >= 0;
}

int32_t planck_gui_window_raise(uint64_t host, uint64_t from_host) {
    BORROW_SHELL(s, host);
    BORROW_SHELL(from, from_host);
    if (!s || !from || s->dead || from->dead || s->kind != from->kind) return 0;
    if (s->kind == UI_SURFACE_WAYLAND) return raise_wayland(from, from_host, host);
    if (s->kind != UI_SURFACE_XCB || !s->xcb) return 0;
    // Source 2 is a direct request of the user's, such as a taskbar's. A window manager keeps
    // focus from windows that come forward by themselves.
    xcb_client_message_event_t m = {
        .response_type = XCB_CLIENT_MESSAGE, .format = 32, .window = s->xwin,
        .type = intern(s->xcb, "_NET_ACTIVE_WINDOW"), .data.data32 = { 2, XCB_CURRENT_TIME, from->xwin },
    };
    xcb_send_event(s->xcb, 0, s->xroot, XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT | XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY, (const char *)&m);
    return xcb_flush(s->xcb) > 0;
}

// Both report full screen only once they are there.
int32_t planck_gui_window_moving(uint64_t host) {
    (void)host;
    return 0;
}

// Presenting again waits up to 100 ms for the compositor to show the last frame. One it
// skipped is marked and no longer waits.
int32_t planck_gui_window_unshown(uint64_t host) {
    BORROW_SHELL(s, host);
    return s && s->kind == UI_SURFACE_WAYLAND && s->frame_cb && !s->frame_skipped;
}

int32_t planck_gui_window_wake(uint64_t host) {
    BORROW_SHELL(s, host);
    if (!s || s->dead) return 0;
    signal_wake(s);
    return 1;
}
