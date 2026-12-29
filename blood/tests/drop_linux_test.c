// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// scripts/build-blood-gui-linux.sh --test-drop runs against the staged shell
// on a private Xvfb display and an in-process Wayland server socket pair.
#include "shell_linux.c"
#include <assert.h>

static LinuxShell viewer;
static uint64_t host;
static uint8_t output[PD_LIMIT];
static const char batch[] = "file:///synthetic/one%20file\r\nfile:///synthetic/two\r\n";

// The native shell references these on resize. No renderer in this test.
void ui_gpu_resize(UiGpu *g, uint32_t w, uint32_t h, float scale) {
    (void)g; (void)w; (void)h; (void)scale;
    abort();
}
uint32_t ui_gpu_max_dim(const UiGpu *g) { (void)g; abort(); }
uint32_t ui_gpu_upload_image(UiGpu *g, uint32_t id, const uint8_t *rgba, uint64_t len, uint32_t w, uint32_t h) {
    (void)g; (void)id; (void)rgba; (void)len; (void)w; (void)h;
    abort();
}

static int32_t tick(void) { return planck_gui_drop(host, 1, output, sizeof output); }
static void disable(void) { assert(planck_gui_drop(host, 0, NULL, 0) == 0); }

static xcb_connection_t *source;
static xcb_window_t from;
static PlanckDrop *drop;

static void sync_x(xcb_connection_t *c) {
    xcb_get_input_focus_reply_t *r = xcb_get_input_focus_reply(c, xcb_get_input_focus(c), NULL);
    assert(r);
    free(r);
}

static xcb_window_t window(xcb_connection_t *c) {
    xcb_screen_t *screen = xcb_setup_roots_iterator(xcb_get_setup(c)).data;
    xcb_window_t id = xcb_generate_id(c);
    xcb_create_window(c, 0, id, screen->root, 0, 0, 64, 64, 0,
        XCB_WINDOW_CLASS_INPUT_OUTPUT, screen->root_visual, 0, NULL);
    xcb_map_window(c, id);
    sync_x(c);
    return id;
}

static void pump(void) {
    sync_x(source);
    sync_x(viewer.xcb);
    pump_x11(&viewer);
    sync_x(viewer.xcb); // fence the requests issued by the event callbacks
}

static void registration(xcb_atom_t aware, bool enabled) {
    sync_x(viewer.xcb);
    xcb_get_property_reply_t *r = xcb_get_property_reply(source,
        xcb_get_property(source, 0, viewer.xwin, aware, XCB_ATOM_ATOM, 0, 1), NULL);
    assert(r);
    if (enabled) {
        assert(r->format == 32 && r->value_len == 1 && *(uint32_t *)xcb_get_property_value(r) == 5);
    } else assert(r->type == XCB_NONE);
    free(r);
}

static void enable_x(void) {
    assert(tick() == 0);
    sync_x(viewer.xcb);
    assert(tick() == 0);
    drop = viewer.planck_drop;
    registration(drop->aware, true);
}

static void message(xcb_atom_t type, uint32_t flags, uint32_t data, uint32_t action) {
    xcb_client_message_event_t m = {
        .response_type = XCB_CLIENT_MESSAGE, .format = 32, .type = type,
        .window = viewer.xwin, .data.data32 = { from, flags, data, 0, action }
    };
    xcb_send_event(source, 0, viewer.xwin, 0, (const char *)&m);
}

static xcb_generic_event_t *next_event(unsigned type) {
    sync_x(viewer.xcb);
    sync_x(source);
    xcb_generic_event_t *event = xcb_poll_for_event(source);
    assert(event && (event->response_type & 127) == type);
    return event;
}

static void expect(xcb_atom_t type, bool success) {
    xcb_client_message_event_t *m = (void *)next_event(XCB_CLIENT_MESSAGE);
    assert(m->window == from && m->type == type && m->data.data32[0] == viewer.xwin);
    assert((m->data.data32[1] & 1u) == success);
    assert(m->data.data32[type == drop->status ? 4 : 2] == (success ? drop->copy : XCB_NONE));
    free(m);
}

static void enter(bool external, bool uri) {
    uint32_t formats[] = { XCB_ATOM_STRING, XCB_ATOM_INTEGER, XCB_ATOM_CARDINAL,
                          uri ? drop->uri : XCB_ATOM_ATOM };
    if (external) xcb_change_property(source, XCB_PROP_MODE_REPLACE, from, drop->types,
        XCB_ATOM_ATOM, 32, 4, formats);
    message(drop->enter, (5u << 24) | external, formats[3], 0);
    message(drop->position, 0, 0, drop->copy);
    pump();
    if (external) { assert(tick() == 0); pump(); }
    assert(tick() == (uri ? -3 : 0));
    expect(drop->status, uri);
}

static xcb_selection_request_event_t request(void) {
    message(drop->drop, 0, XCB_CURRENT_TIME, 0);
    pump();
    xcb_selection_request_event_t *event = (void *)next_event(XCB_SELECTION_REQUEST);
    assert(event->owner == from && event->requestor != viewer.xwin);
    assert(event->target == drop->uri && event->selection == drop->selection);
    xcb_selection_request_event_t result = *event;
    free(event);
    return result;
}

static void notify(xcb_selection_request_event_t req, bool accepted) {
    union { xcb_selection_notify_event_t event; char wire[32]; } n = {
        .event = { .response_type = XCB_SELECTION_NOTIFY, .requestor = req.requestor,
            .time = req.time, .selection = req.selection, .target = req.target,
            .property = accepted ? req.property : XCB_NONE }
    };
    xcb_send_event(source, 0, req.requestor, 0, n.wire);
    pump();
}

static void chunk(xcb_selection_request_event_t req, const char *data, size_t size) {
    xcb_change_property(source, XCB_PROP_MODE_REPLACE, req.requestor, req.property,
        req.target, 8, (uint32_t)size, data);
}

static void check_batch(void) {
    pump();
    assert(tick() == 0); // property, then owner confirmation
    pump();
    assert(tick() == sizeof batch - 1 && !memcmp(output, batch, sizeof batch - 1));
    expect(drop->finished, true);
    assert(tick() == 0);
}

static void test_destroy(void) {
    xcb_window_t win = viewer.xwin;
    uint32_t mask = XCB_EVENT_MASK_STRUCTURE_NOTIFY;
    xcb_change_window_attributes(viewer.xcb, win, XCB_CW_EVENT_MASK, &mask);
    xcb_change_window_attributes(viewer.xcb, from, XCB_CW_EVENT_MASK, &mask);
    sync_x(viewer.xcb);
    unsigned tail = viewer.tail;

    // Neither a SendEvent impersonating the server nor a real notification
    // for another window on this connection ends the viewer.
    union { xcb_destroy_notify_event_t event; char wire[32]; } fake = {
        .event = { .response_type = XCB_DESTROY_NOTIFY, .event = win, .window = win }
    };
    xcb_send_event(source, 0, win, 0, fake.wire);
    xcb_destroy_window(source, from);
    pump();
    assert(!viewer.dead && viewer.xwin == win && viewer.tail == tail);

    // Like xdotool windowclose, destroy the actual drawable from another client.
    xcb_destroy_window(source, win);
    pump();
    assert(viewer.dead && viewer.xwin == XCB_NONE);
    assert(viewer.tail == (tail + 1) % INBOX_CAP && viewer.inbox[tail].kind == EV_QUIT);
    assert(tick() == -2 && !viewer.planck_drop);
    // A final decoded image may still arrive before the app drains EV_QUIT.
    viewer.gpu = (UiGpu *)&viewer;
    assert(!blood_linux_image(host, 0, output, 4, 1, 1));
    viewer.gpu = NULL;
    puts("Xvfb passed: ignored synthetic and unrelated destroys, quit on viewer destruction");
}

static void test_x(void) {
    assert(!getenv("DISPLAY") && !getenv("WAYLAND_DISPLAY"));
    const char *display = getenv("PLANCK_TEST_XVFB");
    assert(display && display[0] == ':');
    viewer.kind = UI_SURFACE_XCB;
    viewer.xcb = xcb_connect(display, NULL);
    source = xcb_connect(display, NULL);
    assert(!xcb_connection_has_error(viewer.xcb) && !xcb_connection_has_error(source));
    viewer.xwin = window(viewer.xcb);
    from = window(source);
    enable_x();
    xcb_set_selection_owner(source, from, drop->selection, XCB_CURRENT_TIME);
    enter(false, true);
    xcb_selection_request_event_t req = request();
    // A window-manager message arriving mid-conversion must reach Blood.
    viewer.wm_protocols = XCB_ATOM_WM_CLASS;
    viewer.wm_delete = from;
    message(viewer.wm_protocols, 0, 0, 0);
    pump();
    assert(!viewer.dead && viewer.xwin != XCB_NONE);
    assert(viewer.head != viewer.tail && viewer.inbox[viewer.head].kind == EV_QUIT);
    chunk(req, batch, sizeof batch - 1);
    notify(req, true);
    check_batch();

    enter(true, false);
    message(drop->drop, 0, 0, 0);
    pump();
    assert(tick() == -1);
    expect(drop->finished, false);
    enter(true, true);
    req = request();
    notify(req, false);
    assert(tick() == -1);
    expect(drop->finished, false);

    enter(true, true);
    req = request();
    uint32_t size = sizeof batch - 1;
    xcb_change_property(source, XCB_PROP_MODE_REPLACE, req.requestor, req.property,
        drop->incr, 32, 1, &size);
    notify(req, true);
    pump();
    assert(tick() == 0);
    sync_x(viewer.xcb);
    chunk(req, batch, 11);
    pump(); pump();
    assert(tick() == 0);
    sync_x(viewer.xcb);
    chunk(req, batch + 11, size - 11);
    pump(); pump();
    assert(tick() == 0);
    sync_x(viewer.xcb);
    chunk(req, "", 0);
    pump();
    check_batch();

    enter(false, true);
    req = request();
    chunk(req, batch, size);
    notify(req, true);
    xcb_atom_t aware = drop->aware, finished = drop->finished;
    // Leave another entire drag queued on the server across reconnect.
    message(drop->enter, 5u << 24, drop->uri, 0);
    message(drop->position, 0, 0, drop->copy);
    message(drop->drop, 0, 0, 0);
    sync_x(source);
    disable();
    registration(aware, false);
    xcb_client_message_event_t *m = (void *)next_event(XCB_CLIENT_MESSAGE);
    assert(m->type == finished && !m->data.data32[1]);
    free(m);
    enable_x();
    pump();
    assert(tick() == 0 && !drop->source);
    sync_x(source);
    assert(!xcb_poll_for_event(source));
    disable();
    test_destroy();
    xcb_disconnect(source);
    xcb_disconnect(viewer.xcb);
    viewer.xcb = NULL;
    puts("Xvfb XDND passed: URI batch, type list, WM event, refusals, INCR, disable and reconnect");
}

#include "drop_wayland_test.h"

int main(void) {
    assert(!pthread_mutex_init(&viewer.mu, NULL));
    host = ui_host_table_alloc(&g_shells, &viewer);
    assert(host);
    test_wayland();
    test_x();
    assert(ui_host_table_close(&g_shells, host, NULL, NULL));
    assert(tick() == -2);
    pthread_mutex_destroy(&viewer.mu);
    return 0;
}
