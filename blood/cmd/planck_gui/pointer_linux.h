// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// Included in the pinned UI shell translation unit, on the GUI thread only.
#include <xcb/xinput.h>
#include "cursor_linux.h"
#include "relative-pointer.h"
#include "pointer-constraints.h"

static struct {
    LinuxShell *owner;
    double x, y;
    uint8_t opcode;
    xcb_window_t bounds;
    xcb_rectangle_t picture;
    struct wl_pointer *pointer;
    struct zwp_confined_pointer_v1 *confined;
    struct zwp_pointer_constraints_v1 *constraints;
    struct zwp_relative_pointer_manager_v1 *manager;
    struct zwp_locked_pointer_v1 *lock;
    struct zwp_relative_pointer_v1 *relative;
    bool active;
} grab;

static void pointer_global(void *data, struct wl_registry *registry, uint32_t name,
                           const char *iface, uint32_t version) {
    (void)data; (void)version;
    if (!strcmp(iface, "zwp_pointer_constraints_v1"))
        grab.constraints = wl_registry_bind(registry, name, &zwp_pointer_constraints_v1_interface, 1);
    if (!grab.picture.width && !strcmp(iface, "zwp_relative_pointer_manager_v1"))
        grab.manager = wl_registry_bind(registry, name, &zwp_relative_pointer_manager_v1_interface, 1);
}
static void pointer_remove(void *data, struct wl_registry *registry, uint32_t name) {
    (void)data; (void)registry; (void)name;
}
static void pointer_locked(void *data, struct zwp_locked_pointer_v1 *lock) {
    (void)data; (void)lock;
    grab.active = true;
}
static void pointer_unlocked(void *data, struct zwp_locked_pointer_v1 *lock) {
    (void)data; (void)lock;
    // A persistent lock takes hold again on the next pointer enter.
    grab.active = false;
}
static void pointer_delta(void *data, struct zwp_relative_pointer_v1 *p,
                          uint32_t hi, uint32_t lo, wl_fixed_t dx, wl_fixed_t dy,
                          wl_fixed_t raw_x, wl_fixed_t raw_y) {
    (void)data; (void)p; (void)hi; (void)lo; (void)dx; (void)dy;
    if (!grab.active) return;
    grab.x += wl_fixed_to_double(raw_x);
    grab.y += wl_fixed_to_double(raw_y);
}

static void pointer_confined(void *data, struct zwp_confined_pointer_v1 *p) {
    (void)data;
    if (p == grab.confined) grab.active = true;
}
static void pointer_unconfined(void *data, struct zwp_confined_pointer_v1 *p) {
    (void)data;
    // A persistent constraint can reactivate on the next pointer enter.
    if (p == grab.confined) grab.active = false;
}

static bool lock_wayland(LinuxShell *s) {
    static const struct wl_registry_listener globals = {pointer_global, pointer_remove};
    static const struct zwp_locked_pointer_v1_listener locked = {pointer_locked, pointer_unlocked};
    static const struct zwp_relative_pointer_v1_listener motion = {pointer_delta};
    if (!s->wl_ptr || !s->wl_surf) return false;
    struct wl_registry *reg = wl_display_get_registry(s->wl_dpy);
    if (!reg) return false;
    wl_registry_add_listener(reg, &globals, NULL);
    int rc = wl_display_roundtrip(s->wl_dpy);
    wl_registry_destroy(reg);
    if (rc < 0 || !grab.constraints || !s->wl_ptr || !s->wl_surf || !s->focused) return false;
    grab.pointer = s->wl_ptr;
    if (grab.picture.width) {
        static const struct zwp_confined_pointer_v1_listener listener = {
            pointer_confined, pointer_unconfined
        };
        if (!s->wl_comp) return false;
        struct wl_region *r = wl_compositor_create_region(s->wl_comp);
        if (!r) return false;
        wl_region_add(r, grab.picture.x, grab.picture.y, grab.picture.width, grab.picture.height);
        grab.confined = zwp_pointer_constraints_v1_confine_pointer(grab.constraints, s->wl_surf,
            s->wl_ptr, r, ZWP_POINTER_CONSTRAINTS_V1_LIFETIME_PERSISTENT);
        wl_region_destroy(r);
        if (!grab.confined || zwp_confined_pointer_v1_add_listener(grab.confined, &listener, NULL) < 0)
            return false;
        wl_display_flush(s->wl_dpy);
        return !wl_display_get_error(s->wl_dpy);
    }
    if (!grab.manager) return false;
    grab.relative = zwp_relative_pointer_manager_v1_get_relative_pointer(grab.manager, s->wl_ptr);
    grab.lock = zwp_pointer_constraints_v1_lock_pointer(grab.constraints, s->wl_surf,
        s->wl_ptr, NULL, ZWP_POINTER_CONSTRAINTS_V1_LIFETIME_PERSISTENT);
    if (!grab.relative || !grab.lock) return false;
    zwp_relative_pointer_v1_add_listener(grab.relative, &motion, NULL);
    zwp_locked_pointer_v1_add_listener(grab.lock, &locked, NULL);
    return wl_display_roundtrip(s->wl_dpy) >= 0;
}

static bool select_motion(LinuxShell *s, uint32_t bits) {
    struct { xcb_input_event_mask_t header; uint32_t mask; } selection = {
        {XCB_INPUT_DEVICE_ALL_MASTER, 1}, bits
    };
    xcb_generic_error_t *error = xcb_request_check(s->xcb,
        xcb_input_xi_select_events_checked(s->xcb, s->xroot, 1, &selection.header));
    if (!error) return true;
    free(error);
    return false;
}

// An input-only child supplies confine_to without covering the video. Send
// ordinary motion and button events to the parent in its own coordinates.
// XCB_NONE leaves the cursor set by the toolkit or the remote cursor bridge.
static bool confine_x11(LinuxShell *s) {
    xcb_rectangle_t r = grab.picture;
    xcb_window_t bounds = xcb_generate_id(s->xcb);
    if (!cursor_request(s->xcb, xcb_create_window_checked(s->xcb, 0, bounds, s->xwin,
            r.x, r.y, r.width, r.height, 0, XCB_WINDOW_CLASS_INPUT_ONLY,
            XCB_COPY_FROM_PARENT, 0, NULL))) return false;
    grab.bounds = bounds;
    xcb_map_window(s->xcb, bounds);
    uint16_t mask = XCB_EVENT_MASK_POINTER_MOTION | XCB_EVENT_MASK_BUTTON_PRESS |
                    XCB_EVENT_MASK_BUTTON_RELEASE;
    xcb_grab_pointer_reply_t *reply = xcb_grab_pointer_reply(s->xcb,
        xcb_grab_pointer(s->xcb, 0, s->xwin, mask, XCB_GRAB_MODE_ASYNC,
                         XCB_GRAB_MODE_ASYNC, bounds, XCB_NONE, XCB_CURRENT_TIME), NULL);
    grab.active = reply && reply->status == XCB_GRAB_STATUS_SUCCESS;
    free(reply);
    return grab.active;
}

static bool lock_x11(LinuxShell *s) {
    const xcb_query_extension_reply_t *ext = xcb_get_extension_data(s->xcb, &xcb_input_id);
    if (!ext || !ext->present) return false;
    xcb_input_xi_query_version_reply_t *v = xcb_input_xi_query_version_reply(s->xcb,
        xcb_input_xi_query_version(s->xcb, 2, 1), NULL);
    if (!v) return false;
    free(v);
    xcb_query_pointer_reply_t *at = xcb_query_pointer_reply(s->xcb, xcb_query_pointer(s->xcb, s->xwin), NULL);
    xcb_get_geometry_reply_t *size = xcb_get_geometry_reply(s->xcb, xcb_get_geometry(s->xcb, s->xwin), NULL);
    if (!at || !size) { free(at); free(size); return false; }
    int16_t x = (int16_t)fmax(0, fmin(at->win_x, size->width - 1));
    int16_t y = (int16_t)fmax(0, fmin(at->win_y, size->height - 1));
    free(at);
    free(size);
    // One pixel keeps the cursor still while the raw motion goes on.
    grab.bounds = xcb_generate_id(s->xcb);
    bool made = cursor_request(s->xcb, xcb_create_window_checked(s->xcb, 0, grab.bounds, s->xwin,
        x, y, 1, 1, 0, XCB_WINDOW_CLASS_INPUT_ONLY, XCB_COPY_FROM_PARENT, 0, NULL));
    if (!made) { grab.bounds = 0; return false; }
    xcb_map_window(s->xcb, grab.bounds);
    xcb_cursor_t blank = invisible_x11_cursor(s);
    if (!blank) return false;
    xcb_grab_pointer_reply_t *reply = xcb_grab_pointer_reply(s->xcb,
        xcb_grab_pointer(s->xcb, 0, s->xwin, XCB_EVENT_MASK_BUTTON_PRESS | XCB_EVENT_MASK_BUTTON_RELEASE,
                         XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC, grab.bounds, blank, XCB_CURRENT_TIME), NULL);
    xcb_free_cursor(s->xcb, blank);
    bool ok = reply && reply->status == XCB_GRAB_STATUS_SUCCESS;
    free(reply);
    if (!ok) return false;
    grab.active = true;
    grab.opcode = ext->major_opcode;
    return select_motion(s, XCB_INPUT_XI_EVENT_MASK_RAW_MOTION);
}

static void planck_x11_motion(LinuxShell *s, xcb_generic_event_t *ev) {
    if (s != grab.owner || !s->focused || !grab.opcode) return;
    xcb_input_raw_motion_event_t *m = (void *)ev;
    if (m->extension != grab.opcode || m->event_type != XCB_INPUT_RAW_MOTION || !m->valuators_len) return;
    uint32_t mask = *xcb_input_raw_button_press_valuator_mask(m);
    xcb_input_fp3232_t *v = xcb_input_raw_button_press_axisvalues_raw(m);
    if (mask & 1u) { grab.x += v->integral + v->frac / 4294967296.0; ++v; }
    if (mask & 2u) grab.y += v->integral + v->frac / 4294967296.0;
}

static void release_native_pointer(void) {
    if (grab.bounds) {
        if (grab.active) xcb_ungrab_pointer(grab.owner->xcb, XCB_CURRENT_TIME);
        xcb_destroy_window(grab.owner->xcb, grab.bounds);
        xcb_flush(grab.owner->xcb);
    }
    if (grab.opcode && grab.owner->xcb) {
        select_motion(grab.owner, 0);
        xcb_ungrab_pointer(grab.owner->xcb, XCB_CURRENT_TIME);
        xcb_flush(grab.owner->xcb);
    }
    if (grab.confined) zwp_confined_pointer_v1_destroy(grab.confined);
    if (grab.lock) {
        zwp_locked_pointer_v1_destroy(grab.lock);
        planck_wc_reset(grab.owner);
    }
    if (grab.relative) zwp_relative_pointer_v1_destroy(grab.relative);
    if (grab.constraints) zwp_pointer_constraints_v1_destroy(grab.constraints);
    if (grab.manager) zwp_relative_pointer_manager_v1_destroy(grab.manager);
    if (grab.owner && grab.owner->wl_dpy) wl_display_flush(grab.owner->wl_dpy);
    memset(&grab, 0, sizeof(grab));
}

int32_t planck_gui_confine(uint64_t host, int32_t enable, double vw, double vh,
                           double x, double y, double w, double h) {
    BORROW_SHELL(s, host);
    // A relative hold is planck_gui_pointer's to end.
    if (!enable && grab.owner && !grab.picture.width) return 0;
    if (!enable || !s || s->dead || !s->focused || !(vw > 0 && vh > 0 && w > 0 && h > 0))
        goto fail;
    // XCB uses physical pixels, Wayland uses surface coordinates.
    double scale = s->xcb ? effective_scale(s) : ui_scale_of(s);
    double left = ceil(fmax(0, x) * scale), top = ceil(fmax(0, y) * scale);
    double right = ceil(fmin(vw, x + w) * scale), bottom = ceil(fmin(vh, y + h) * scale);
    if (!(left < right && top < bottom && right <= INT16_MAX && bottom <= INT16_MAX))
        goto fail;
    xcb_rectangle_t r = {(int16_t)left, (int16_t)top, (uint16_t)(right-left), (uint16_t)(bottom-top)};
    if (grab.owner && (grab.owner != s || memcmp(&grab.picture, &r, sizeof(r)) ||
        (grab.pointer && grab.pointer != s->wl_ptr))) release_native_pointer();
    if (!grab.owner) {
        grab.owner = s;
        grab.picture = r;
        if (!(s->xcb ? confine_x11(s) : s->wl_dpy && lock_wayland(s))) goto fail;
    }
    return grab.active ? 1 : 2;
fail:
    release_native_pointer();
    return 0;
}

int32_t planck_gui_pointer(uint64_t host, int32_t enable, double *dx, double *dy) {
    BORROW_SHELL(s, host);
    if (!enable && grab.picture.width) return 0;
    if (!s || !enable || s->dead || !s->focused) {
        release_native_pointer();
        return 0;
    }
    if (grab.owner && (grab.owner != s || grab.picture.width || (grab.pointer && grab.pointer != s->wl_ptr)))
        release_native_pointer();
    if (!grab.owner) {
        grab.owner = s;
        if (!(s->xcb ? lock_x11(s) : s->wl_dpy && lock_wayland(s))) {
            release_native_pointer();
            return 0;
        }
    }
    // Wayland pointer constraints suppress motion but leave the cursor image
    // up to the client. A new enter serial also needs a fresh hide request.
    if (grab.lock && grab.active) planck_wayland_cursor(s, 1, 0, 0, 0, 0, 0, NULL, 0);
    *dx = grab.x; *dy = grab.y;
    grab.x = grab.y = 0;
    return grab.active ? 1 : 2;
}

int32_t planck_gui_pointer_place(uint64_t host, double vw, double vh, double x, double y) {
    BORROW_SHELL(s, host);
    if (!s || s->dead || !(x >= 0 && y >= 0 && x <= vw && y <= vh)) return 0;
    if (s->wl_dpy) {
        // Only a hint, which the compositor follows as the lock goes, if at all.
        if (!grab.lock || grab.owner != s) return 0;
        double scale = ui_scale_of(s);
        zwp_locked_pointer_v1_set_cursor_position_hint(grab.lock,
            wl_fixed_from_double(x * scale), wl_fixed_from_double(y * scale));
        wl_surface_commit(s->wl_surf);
        wl_display_flush(s->wl_dpy);
        return 1;
    }
    if (!s->xcb || !s->xwin || !s->focused) return 0;
    double scale = effective_scale(s);
    // The picture's far edge is one past its last pixel.
    int16_t px = (int16_t)fmin(fmax(0, ceil(vw * scale) - 1), floor(x * scale));
    int16_t py = (int16_t)fmin(fmax(0, ceil(vh * scale) - 1), floor(y * scale));
    if (grab.owner == s && grab.opcode) {
        const uint32_t to[] = {(uint32_t)(int32_t)px, (uint32_t)(int32_t)py};
        xcb_configure_window(s->xcb, grab.bounds, XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y, to);
    }
    xcb_warp_pointer(s->xcb, XCB_NONE, s->xwin, 0, 0, 0, 0, px, py);
    xcb_flush(s->xcb);
    return 1;
}

// X11 and Wayland deliver their physical keys and first three buttons in the
// toolkit event batch. Only Back and Forward come through the edge queue.
// Mode 3 is Settings recording a chord, which may be one the toolkit acts on.
static bool keys_recorded;

int32_t planck_gui_keys_enable(uint64_t host, int32_t mode) {
    BORROW_SHELL(s, host);
    if (mode <= 0) edge_count = 0;
    edge_shell = s;
    edge_mode = mode > 0 ? mode : 0;
    keys_recorded = mode == 3;
    return 1;
}

// The buttons down now, as 1 << planck.input.Button, or -1 if the display
// can't tell. A release can go to nobody when another client takes the mouse.
int32_t planck_gui_buttons_down(uint64_t host) {
    BORROW_SHELL(s, host);
    if (!s) return -1;
    return s->xcb ? x11_buttons_down(s) : (int32_t)wayland_buttons;
}
