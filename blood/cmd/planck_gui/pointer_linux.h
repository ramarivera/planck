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
    struct zwp_pointer_constraints_v1 *constraints;
    struct zwp_relative_pointer_manager_v1 *manager;
    struct zwp_locked_pointer_v1 *lock;
    struct zwp_relative_pointer_v1 *relative;
    bool active, lost;
} grab;

static void pointer_global(void *data, struct wl_registry *registry, uint32_t name,
                           const char *iface, uint32_t version) {
    (void)data; (void)version;
    if (!strcmp(iface, "zwp_pointer_constraints_v1"))
        grab.constraints = wl_registry_bind(registry, name, &zwp_pointer_constraints_v1_interface, 1);
    if (!strcmp(iface, "zwp_relative_pointer_manager_v1"))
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
    grab.active = false;
    grab.lost = true;
}
static void pointer_delta(void *data, struct zwp_relative_pointer_v1 *p,
                          uint32_t hi, uint32_t lo, wl_fixed_t dx, wl_fixed_t dy,
                          wl_fixed_t raw_x, wl_fixed_t raw_y) {
    (void)data; (void)p; (void)hi; (void)lo; (void)dx; (void)dy;
    if (!grab.active) return;
    grab.x += wl_fixed_to_double(raw_x);
    grab.y += wl_fixed_to_double(raw_y);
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
    if (rc < 0 || !grab.manager || !grab.constraints || !s->wl_ptr || !s->focused) return false;
    grab.relative = zwp_relative_pointer_manager_v1_get_relative_pointer(grab.manager, s->wl_ptr);
    grab.lock = zwp_pointer_constraints_v1_lock_pointer(grab.constraints, s->wl_surf,
        s->wl_ptr, NULL, ZWP_POINTER_CONSTRAINTS_V1_LIFETIME_ONESHOT);
    if (!grab.relative || !grab.lock) return false;
    zwp_relative_pointer_v1_add_listener(grab.relative, &motion, NULL);
    zwp_locked_pointer_v1_add_listener(grab.lock, &locked, NULL);
    return wl_display_roundtrip(s->wl_dpy) >= 0 && grab.active;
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

static bool lock_x11(LinuxShell *s) {
    const xcb_query_extension_reply_t *ext = xcb_get_extension_data(s->xcb, &xcb_input_id);
    if (!ext || !ext->present) return false;
    xcb_input_xi_query_version_reply_t *v = xcb_input_xi_query_version_reply(s->xcb,
        xcb_input_xi_query_version(s->xcb, 2, 1), NULL);
    if (!v) return false;
    free(v);
    xcb_cursor_t blank = invisible_x11_cursor(s);
    if (!blank) return false;
    xcb_grab_pointer_reply_t *reply = xcb_grab_pointer_reply(s->xcb,
        xcb_grab_pointer(s->xcb, 0, s->xwin, XCB_EVENT_MASK_BUTTON_PRESS | XCB_EVENT_MASK_BUTTON_RELEASE,
                         XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC, s->xwin, blank, XCB_CURRENT_TIME), NULL);
    xcb_free_cursor(s->xcb, blank);
    bool ok = reply && reply->status == XCB_GRAB_STATUS_SUCCESS;
    free(reply);
    if (!ok) return false;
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
    if (grab.opcode && grab.owner->xcb) {
        select_motion(grab.owner, 0);
        xcb_ungrab_pointer(grab.owner->xcb, XCB_CURRENT_TIME);
        xcb_flush(grab.owner->xcb);
    }
    if (grab.lock) {
        zwp_locked_pointer_v1_destroy(grab.lock);
        planck_wc_reset(grab.owner);
    }
    if (grab.relative) zwp_relative_pointer_v1_destroy(grab.relative);
    if (grab.constraints) zwp_pointer_constraints_v1_destroy(grab.constraints);
    if (grab.manager) zwp_relative_pointer_manager_v1_destroy(grab.manager);
    memset(&grab, 0, sizeof(grab));
}

int32_t planck_gui_pointer(uint64_t host, int32_t enable, double *dx, double *dy) {
    BORROW_SHELL(s, host);
    if (!s || !enable || !s->focused || grab.lost) {
        release_native_pointer();
        return 0;
    }
    if (!grab.owner) {
        grab.owner = s;
        if (!(s->xcb ? lock_x11(s) : s->wl_dpy && lock_wayland(s))) {
            release_native_pointer();
            return 0;
        }
    }
    // Wayland pointer constraints suppress motion but leave the cursor image
    // up to the client. A new enter serial also needs a fresh hide request.
    if (grab.lock) planck_wayland_cursor(s, 1, 0, 0, 0, 0, 0, NULL, 0);
    *dx = grab.x; *dy = grab.y;
    grab.x = grab.y = 0;
    return 1;
}

// X11 and Wayland deliver their physical keys in the toolkit event batch.
int32_t planck_gui_keys_enable(int32_t enable) { (void)enable; return 1; }
int32_t planck_gui_keys_read(uint64_t through, uint32_t *code) { (void)through; (void)code; return 0; }
