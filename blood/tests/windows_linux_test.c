// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// scripts/build-blood-gui-linux.sh --test-windows runs against the staged shell: two windows of
// ours on a private Xvfb display, then with a libwayland server of its own in a thread.
#include "shell_linux.c"
#include <assert.h>
#include <sys/socket.h>
#include <wayland-server.h>
#include "xdg-activation-server.h"

static LinuxShell stream, launcher;
static uint64_t stream_host, launcher_host;

// The native shell references these on resize. No renderer in this test.
void ui_gpu_resize(UiGpu *g, uint32_t w, uint32_t h, float scale) { (void)g; (void)w; (void)h; (void)scale; abort(); }
uint32_t ui_gpu_max_dim(const UiGpu *g) { (void)g; abort(); }
uint32_t ui_gpu_upload_image(UiGpu *g, uint32_t id, const uint8_t *rgba, uint64_t len, uint32_t w, uint32_t h) {
    (void)g; (void)id; (void)rgba; (void)len; (void)w; (void)h;
    abort();
}

static void sync_x(xcb_connection_t *c) {
    xcb_get_input_focus_reply_t *r = xcb_get_input_focus_reply(c, xcb_get_input_focus(c), NULL);
    assert(r);
    free(r);
}

static void open_x(LinuxShell *s, const char *display, int16_t x, int16_t y, uint16_t w, uint16_t h) {
    s->kind = UI_SURFACE_XCB;
    s->xcb = xcb_connect(display, NULL);
    assert(!xcb_connection_has_error(s->xcb));
    xcb_screen_t *screen = xcb_setup_roots_iterator(xcb_get_setup(s->xcb)).data;
    s->xroot = screen->root;
    s->xwin = xcb_generate_id(s->xcb);
    xcb_create_window(s->xcb, 0, s->xwin, screen->root, x, y, w, h, 0,
        XCB_WINDOW_CLASS_INPUT_OUTPUT, screen->root_visual, 0, NULL);
    xcb_map_window(s->xcb, s->xwin);
    sync_x(s->xcb);
}

static void placed(int16_t x, int16_t y) {
    assert(planck_gui_window_place(stream_host, launcher_host) == 1);
    sync_x(stream.xcb);
    xcb_get_geometry_reply_t *g = xcb_get_geometry_reply(launcher.xcb, xcb_get_geometry(launcher.xcb, stream.xwin), NULL);
    assert(g && g->x == x && g->y == y);
    free(g);
}

static void test_x(void) {
    const char *display = getenv("PLANCK_TEST_XVFB");
    assert(display && display[0] == ':');
    open_x(&launcher, display, 40, 30, 400, 300);
    open_x(&stream, display, 0, 0, 200, 100);
    placed(140, 130);
    // A larger one keeps its corner on the launcher, and so on its screen.
    uint32_t size[2] = { 600, 200 };
    xcb_configure_window(stream.xcb, stream.xwin, XCB_CONFIG_WINDOW_WIDTH | XCB_CONFIG_WINDOW_HEIGHT, size);
    placed(40, 80);

    // What a window manager hears.
    xcb_connection_t *wm = xcb_connect(display, NULL);
    uint32_t mask = XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT;
    assert(!xcb_request_check(wm, xcb_change_window_attributes_checked(wm, stream.xroot, XCB_CW_EVENT_MASK, &mask)));
    assert(planck_gui_window_raise(stream_host, launcher_host) == 1);
    sync_x(stream.xcb);
    sync_x(wm);
    xcb_client_message_event_t *m = NULL;
    for (xcb_generic_event_t *e; !m && (e = xcb_poll_for_event(wm));) {
        if ((e->response_type & 0x7f) == XCB_CLIENT_MESSAGE) m = (void *)e;
        else free(e);
    }
    assert(m && m->window == stream.xwin && m->type == intern(wm, "_NET_ACTIVE_WINDOW"));
    assert(m->data.data32[0] == 2 && m->data.data32[2] == launcher.xwin);
    free(m);
    assert(!planck_gui_window_moving(stream_host) && !planck_gui_window_unshown(stream_host));
    xcb_disconnect(wm);
    xcb_disconnect(stream.xcb);
    xcb_disconnect(launcher.xcb);
    stream.xcb = launcher.xcb = NULL;
}

// The server's side. Its thread is idle whenever the test reads these.
static struct wl_resource *asked_for, *vouched;
static uint32_t serial;
static bool late;
static struct wl_resource *held;
static char passed[64];

static void drop_resource(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static void token_serial(struct wl_client *c, struct wl_resource *r, uint32_t n, struct wl_resource *seat) {
    (void)c; (void)r;
    assert(seat);
    serial = n;
}
static void token_app(struct wl_client *c, struct wl_resource *r, const char *id) { (void)c; (void)r; (void)id; }
static void token_surface(struct wl_client *c, struct wl_resource *r, struct wl_resource *surface) {
    (void)c; (void)r;
    vouched = surface;
}
static void token_commit(struct wl_client *c, struct wl_resource *r) {
    (void)c;
    if (late) held = r;
    else xdg_activation_token_v1_send_done(r, "from-the-launcher");
}
static const struct xdg_activation_token_v1_interface token_calls = {
    .set_serial = token_serial, .set_app_id = token_app, .set_surface = token_surface,
    .commit = token_commit, .destroy = drop_resource,
};
static void get_token(struct wl_client *c, struct wl_resource *r, uint32_t id) {
    (void)r;
    wl_resource_set_implementation(wl_resource_create(c, &xdg_activation_token_v1_interface, 1, id), &token_calls, NULL, NULL);
}
static void activate(struct wl_client *c, struct wl_resource *r, const char *token, struct wl_resource *surface) {
    (void)c; (void)r;
    snprintf(passed, sizeof passed, "%s", token);
    asked_for = surface;
}
static const struct xdg_activation_v1_interface activation_calls = {
    .destroy = drop_resource, .get_activation_token = get_token, .activate = activate,
};
static void bind_any(struct wl_client *c, void *data, uint32_t version, uint32_t id) {
    const struct wl_interface *iface = data;
    struct wl_resource *r = wl_resource_create(c, iface, (int)version, id);
    assert(r);
    if (iface == &xdg_activation_v1_interface) wl_resource_set_implementation(r, &activation_calls, NULL, NULL);
}

static void take_global(void *data, struct wl_registry *registry, uint32_t name, const char *iface, uint32_t version) {
    LinuxShell *s = data;
    if (!strcmp(iface, "wl_surface")) s->wl_surf = wl_registry_bind(registry, name, &wl_surface_interface, version);
    if (!strcmp(iface, "wl_seat")) s->wl_seat = wl_registry_bind(registry, name, &wl_seat_interface, version);
}

static void open_wl(LinuxShell *s, struct wl_display *server, int end[2]) {
    static const struct wl_registry_listener globals = { .global = take_global };
    assert(!socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, end));
    assert(wl_client_create(server, end[0]));
    s->kind = UI_SURFACE_WAYLAND;
    s->wl_dpy = wl_display_connect_to_fd(end[1]);
    assert(s->wl_dpy);
    wl_registry_add_listener(wl_display_get_registry(s->wl_dpy), &globals, s);
}

static void *serve(void *server) { wl_display_run(server); return NULL; }

static void settle(void) { assert(wl_display_roundtrip(stream.wl_dpy) >= 0 && wl_display_roundtrip(launcher.wl_dpy) >= 0); }

// Runs on the server's thread: 't' answers the token held back, anything else ends it.
static int told(int fd, uint32_t mask, void *server) {
    (void)mask;
    char what;
    assert(read(fd, &what, 1) == 1);
    if (what == 't') xdg_activation_token_v1_send_done(held, "late");
    else wl_display_terminate(server);
    return 0;
}

static bool activated(void) {
    for (int i = 0; i < 200 && !asked_for; i++) {
        settle();
        nanosleep(&(struct timespec){ 0, 5000000 }, NULL);
    }
    return asked_for;
}

static void test_wayland(bool offers) {
    struct wl_display *server = wl_display_create();
    assert(server);
    assert(wl_global_create(server, &wl_surface_interface, 1, (void *)&wl_surface_interface, bind_any));
    assert(wl_global_create(server, &wl_seat_interface, 1, (void *)&wl_seat_interface, bind_any));
    if (offers) assert(wl_global_create(server, &xdg_activation_v1_interface, 1, (void *)&xdg_activation_v1_interface, bind_any));
    int a[2], b[2], stop[2];
    open_wl(&stream, server, a);
    open_wl(&launcher, server, b);
    assert(!pipe(stop) && wl_event_loop_add_fd(wl_display_get_event_loop(server), stop[0], WL_EVENT_READABLE, told, server));
    pthread_t thread;
    assert(!pthread_create(&thread, NULL, serve, server));
    settle();
    assert(stream.wl_surf && launcher.wl_surf && launcher.wl_seat);
    assert(wl_clip_acquire(&launcher));
    wl_clip_set_serial(&launcher, 73);

    assert(planck_gui_window_place(stream_host, launcher_host) == 0);
    assert(planck_gui_window_raise(stream_host, launcher_host) == offers);
    if (offers) {
        // The click in the launcher vouches for the stream's window.
        assert(activated() && serial == 73 && vouched && !strcmp(passed, "from-the-launcher"));
        assert(wl_resource_get_client(asked_for) != wl_resource_get_client(vouched) && !raising.token);
        // The compositor can take its time, and a second request replaces the first.
        late = true;
        asked_for = NULL;
        assert(planck_gui_window_raise(stream_host, launcher_host) == 1);
        settle();
        assert(planck_gui_window_raise(stream_host, launcher_host) == 1);
        settle();
        assert(!asked_for && raising.token);
        assert(write(stop[1], "t", 1) == 1 && activated() && !strcmp(passed, "late"));
        // Too late, and the user is elsewhere.
        asked_for = NULL;
        assert(planck_gui_window_raise(stream_host, launcher_host) == 1);
        settle();
        raising.asked_ns -= 3000000000uLL;
        assert(write(stop[1], "t", 1) == 1);
        while (raising.token) settle();
        settle();
        assert(!asked_for);
        late = false;
    }

    // A frame on its way holds the next one up, unless it was given up on.
    assert(!planck_gui_window_unshown(launcher_host));
    struct wl_callback *frame = wl_display_sync(launcher.wl_dpy);
    launcher.frame_cb = frame;
    assert(planck_gui_window_unshown(launcher_host) && !planck_gui_window_unshown(stream_host));
    launcher.frame_skipped = true;
    assert(!planck_gui_window_unshown(launcher_host));
    wl_callback_destroy(frame);
    launcher.frame_cb = NULL;
    launcher.frame_skipped = false;

    wl_clip_release(&launcher);
    assert(write(stop[1], "q", 1) == 1 && !pthread_join(thread, NULL));
    wl_display_disconnect(stream.wl_dpy);
    wl_display_disconnect(launcher.wl_dpy);
    wl_display_destroy_clients(server);
    wl_display_destroy(server);
    close(stop[0]);
    close(stop[1]);
    stream.wl_dpy = launcher.wl_dpy = NULL;
    stream.wl_surf = launcher.wl_surf = NULL;
    stream.wl_seat = launcher.wl_seat = NULL;
}

int main(void) {
    assert(!pthread_mutex_init(&stream.mu, NULL) && !pthread_mutex_init(&launcher.mu, NULL));
    stream_host = ui_host_table_alloc(&g_shells, &stream);
    launcher_host = ui_host_table_alloc(&g_shells, &launcher);
    assert(stream_host && launcher_host);
    test_x();
    test_wayland(true);
    test_wayland(false);
    assert(ui_host_table_close(&g_shells, stream_host, NULL, NULL));
    assert(!planck_gui_window_raise(stream_host, launcher_host) && !planck_gui_window_place(stream_host, launcher_host));
    assert(ui_host_table_close(&g_shells, launcher_host, NULL, NULL));
    puts("windows: ok");
    return 0;
}
