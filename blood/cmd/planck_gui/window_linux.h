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

typedef struct { bool done; char text[256]; } ActivationToken;
static void activation_token_done(void *data, struct xdg_activation_token_v1 *obj, const char *text) {
    (void)obj;
    ActivationToken *t = data;
    t->done = strlen(text) < sizeof t->text;
    if (t->done) strcpy(t->text, text);
}

// The window the user acted in vouches for the other. Each has its own connection, and the
// token is made to be passed between them. The compositor may still only mark the window.
static bool raise_wayland(LinuxShell *s, LinuxShell *from) {
    static const struct xdg_activation_token_v1_listener listener = { activation_token_done };
    ActivationToken token = { 0 };
    struct xdg_activation_v1 *mgr = activation_of(from);
    if (!mgr) return false;
    struct xdg_activation_token_v1 *ask = xdg_activation_v1_get_activation_token(mgr);
    if (ask) {
        xdg_activation_token_v1_add_listener(ask, &listener, &token);
        WlClipState *input = wl_clip_find(from);
        if (input && input->has_serial && from->wl_seat) xdg_activation_token_v1_set_serial(ask, input->last_serial, from->wl_seat);
        if (from->wl_surf) xdg_activation_token_v1_set_surface(ask, from->wl_surf);
        xdg_activation_token_v1_commit(ask);
        if (wl_display_roundtrip(from->wl_dpy) < 0) token.done = false;
        xdg_activation_token_v1_destroy(ask);
    }
    xdg_activation_v1_destroy(mgr);
    wl_display_flush(from->wl_dpy);
    if (!token.done || !(mgr = activation_of(s))) return false;
    bool asked = s->wl_surf != NULL;
    if (asked) xdg_activation_v1_activate(mgr, token.text, s->wl_surf);
    xdg_activation_v1_destroy(mgr);
    return wl_display_flush(s->wl_dpy) >= 0 && asked;
}

int32_t planck_gui_window_raise(uint64_t host, uint64_t from_host) {
    BORROW_SHELL(s, host);
    BORROW_SHELL(from, from_host);
    if (!s || !from || s->dead || from->dead || s->kind != from->kind) return 0;
    if (s->kind == UI_SURFACE_WAYLAND) return raise_wayland(s, from);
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
