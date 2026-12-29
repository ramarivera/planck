// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
#include <stdint.h>
#ifdef __linux__
#include <stdlib.h>
#include <string.h>
#include <xcb/xfixes.h>
#include <wayland-client.h>

// Keep an event subscription open across all three tool calls. Comparing
// the owner at the two endpoints would miss A -> B -> A.
typedef struct {
    xcb_connection_t *x;
    struct wl_display *display;
    struct wl_registry *registry;
    struct wl_seat *seat;
    struct wl_proxy *manager, *device;
    const struct wl_interface *device_type;
    struct wl_proxy *offers[8];
    size_t count;
    int changed, failed;
} owner_watch;

static int watch_x(owner_watch *w) {
    w->x = xcb_connect(NULL, NULL);
    if (!w->x || xcb_connection_has_error(w->x)) return 0;
    xcb_xfixes_query_version_reply_t *v = xcb_xfixes_query_version_reply(w->x,
        xcb_xfixes_query_version(w->x, 2, 0), NULL);
    if (!v) return 0;
    free(v);
    xcb_intern_atom_reply_t *a = xcb_intern_atom_reply(w->x,
        xcb_intern_atom(w->x, 0, 9, "CLIPBOARD"), NULL);
    if (!a) return 0;
    xcb_window_t root = xcb_setup_roots_iterator(xcb_get_setup(w->x)).data->root;
    xcb_generic_error_t *e = xcb_request_check(w->x,
        xcb_xfixes_select_selection_input_checked(w->x, root, a->atom,
            XCB_XFIXES_SELECTION_EVENT_MASK_SET_SELECTION_OWNER |
            XCB_XFIXES_SELECTION_EVENT_MASK_SELECTION_WINDOW_DESTROY |
            XCB_XFIXES_SELECTION_EVENT_MASK_SELECTION_CLIENT_CLOSE));
    free(a);
    if (!e) return 1;
    free(e);
    return 0;
}

// Only the read-only selection events are needed from either data-control
// protocol. Use version 1 so the wire layout is fixed.
static const struct wl_message offer_events[] = {{"offer", "s", NULL}};
static const struct wl_interface *device_args[] = {NULL, &wl_seat_interface};
static const struct wl_message get_device[] = {{"create_data_source","n",NULL},{"get_data_device","no",device_args}};
#define CONTROL(prefix, name, events) \
    static const struct wl_interface name##_offer = {prefix "_offer_v1",1,0,NULL,1,offer_events}; \
    static const struct wl_interface *name##_types[] = {&name##_offer}; \
    static const struct wl_message name##_events[] = { \
        {"data_offer","n",name##_types},{"selection","?o",name##_types}, \
        {"finished","",NULL},{"primary_selection","?o",name##_types} }; \
    static const struct wl_interface name##_device = {prefix "_device_v1",1,0,NULL,events,name##_events}; \
    static const struct wl_interface name##_manager = {prefix "_manager_v1",1,2,get_device,0,NULL}
CONTROL("ext_data_control", ext, 4);
CONTROL("zwlr_data_control", wlr, 3);

static void global(void *data, struct wl_registry *r, uint32_t id, const char *name, uint32_t ver) {
    owner_watch *w = data;
    (void)ver;
    if (!strcmp(name, "wl_seat")) {
        // A utility could choose another seat. Reject ambiguous samples.
        if (w->seat) { w->failed = 1; return; }
        w->seat = wl_registry_bind(r, id, &wl_seat_interface, 1);
    }
    if (!w->manager && (!strcmp(name, ext_manager.name) || !strcmp(name, wlr_manager.name))) {
        int use_ext = !strcmp(name, ext_manager.name);
        w->manager = wl_registry_bind(r, id, use_ext ? &ext_manager : &wlr_manager, 1);
        w->device_type = use_ext ? &ext_device : &wlr_device;
    }
}
static void removed(void *data, struct wl_registry *r, uint32_t id) {
    (void)r; (void)id;
    ((owner_watch *)data)->failed = 1;
}
static void new_offer(void *data, struct wl_proxy *device, struct wl_proxy *obj) {
    (void)device;
    owner_watch *w = data;
    if (w->count < sizeof(w->offers) / sizeof(*w->offers)) w->offers[w->count++] = obj;
    else { w->failed = 1; wl_proxy_destroy(obj); }
}
static void offer(void *data, struct wl_proxy *device, struct wl_proxy *obj) {
    (void)data; (void)device; (void)obj;
}
static void selection(void *data, struct wl_proxy *device, struct wl_proxy *obj) {
    (void)device; (void)obj;
    ((owner_watch *)data)->changed = 1;
}
static void finished(void *data, struct wl_proxy *device) {
    (void)device;
    ((owner_watch *)data)->failed = 1;
}
static int watch_wayland(owner_watch *w) {
    static const struct wl_registry_listener reg = {global, removed};
    static void (*listener[])(void) = {
        (void (*)(void))new_offer, (void (*)(void))selection, (void (*)(void))finished, (void (*)(void))offer
    };
    w->display = wl_display_connect(NULL);
    if (!w->display || !(w->registry = wl_display_get_registry(w->display))) return 0;
    wl_registry_add_listener(w->registry, &reg, w);
    if (wl_display_roundtrip(w->display) < 0 || !w->seat || !w->manager || w->failed) return 0;
    w->device = wl_proxy_marshal_flags(w->manager, 1, w->device_type, 1, 0, NULL, w->seat);
    if (!w->device || wl_proxy_add_listener(w->device, listener, w) < 0) return 0;
    if (wl_display_roundtrip(w->display) < 0 || w->failed) return 0;
    w->changed = 0;
    return 1;
}

static void discard(owner_watch *w) {
    if (w->x) xcb_disconnect(w->x);
    for (size_t i = 0; i < w->count; i++) wl_proxy_destroy(w->offers[i]);
    if (w->device) wl_proxy_destroy(w->device);
    if (w->manager) wl_proxy_destroy(w->manager);
    if (w->seat) wl_seat_destroy(w->seat);
    if (w->registry) wl_registry_destroy(w->registry);
    if (w->display) wl_display_disconnect(w->display);
    free(w);
}

uint64_t planck_clip_watch_start(int32_t wayland) {
    owner_watch *w = calloc(1, sizeof(*w));
    if (!w) return 0;
    if (wayland ? watch_wayland(w) : watch_x(w)) return (uintptr_t)w;
    discard(w);
    return 0;
}

int32_t planck_clip_watch_end(uint64_t handle) {
    owner_watch *w = (owner_watch *)(uintptr_t)handle;
    if (!w) return 0;
    int ok;
    if (w->x) {
        xcb_get_input_focus_reply_t *barrier = xcb_get_input_focus_reply(w->x,
            xcb_get_input_focus(w->x), NULL);
        xcb_generic_event_t *event = xcb_poll_for_event(w->x);
        ok = barrier && !event && !xcb_connection_has_error(w->x);
        free(event);
        free(barrier);
    } else {
        ok = wl_display_roundtrip(w->display) >= 0 && !w->changed && !w->failed;
    }
    discard(w);
    return ok;
}
#else
uint64_t planck_clip_watch_start(int32_t wayland) { (void)wayland; return 0; }
int32_t planck_clip_watch_end(uint64_t handle) { (void)handle; return 0; }
#endif
