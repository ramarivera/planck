// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// A private libwayland server with just the two objects needed by the viewer.
// Pass real wire events and file descriptors through a socket pair.
#include <sys/socket.h>
#include <wayland-server.h>

static struct wl_display *server;
static struct wl_client *peer;
static struct wl_resource *device, *surface;
static WlClipState *state;
static unsigned finishes, accepted, refused;
static int writer = -1;

static void bind_object(struct wl_client *client, void *data, uint32_t version, uint32_t id) {
    const struct wl_interface *iface = data;
    struct wl_resource *r = wl_resource_create(client, iface, (int)version, id);
    assert(r);
    if (iface == &wl_surface_interface) surface = r;
    else device = r;
}

static void bind_global(void *data, struct wl_registry *registry, uint32_t name,
                        const char *iface, uint32_t version) {
    (void)data;
    if (!strcmp(iface, "wl_surface"))
        viewer.wl_surf = wl_registry_bind(registry, name, &wl_surface_interface, version);
    if (!strcmp(iface, "wl_data_device")) {
        state->dev = wl_registry_bind(registry, name, &wl_data_device_interface, version);
        assert(wl_data_device_add_listener(state->dev, &wl_clip_dd_l, state) == 0);
    }
}

static void server_accept(struct wl_client *client, struct wl_resource *r, uint32_t serial,
                          const char *mime) {
    (void)client; (void)r;
    assert(serial == 73);
    if (mime) { assert(!strcmp(mime, PD_MIME)); ++accepted; }
    else ++refused;
}

static void server_receive(struct wl_client *client, struct wl_resource *r,
                           const char *mime, int32_t fd) {
    (void)client; (void)r;
    assert(!strcmp(mime, PD_MIME) && writer < 0);
    writer = fd;
}

static void server_finish(struct wl_client *client, struct wl_resource *r) {
    (void)client; (void)r;
    ++finishes;
}

static void server_actions(struct wl_client *client, struct wl_resource *r,
                           uint32_t actions, uint32_t preferred) {
    (void)client;
    assert(actions == WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY && actions == preferred);
    wl_data_offer_send_action(r, preferred);
}

static void server_destroy(struct wl_client *client, struct wl_resource *r) {
    (void)client;
    wl_resource_destroy(r);
}

static void serve(void) {
    assert(wl_display_flush(viewer.wl_dpy) >= 0);
    assert(wl_event_loop_dispatch(wl_display_get_event_loop(server), 0) >= 0);
    wl_display_flush_clients(server);
}

// Never wait for an event if the test server didn't send anything.
static void dispatch(void) {
    serve();
    struct pollfd sock = { .fd = wl_display_get_fd(viewer.wl_dpy), .events = POLLIN };
    assert(poll(&sock, 1, 0) == 1);
    assert(wl_display_dispatch(viewer.wl_dpy) >= 0);
}

static void offer(const char *mime, bool selection) {
    static const struct wl_data_offer_interface impl = {
        .accept = server_accept, .receive = server_receive, .destroy = server_destroy,
        .finish = server_finish, .set_actions = server_actions
    };
    struct wl_resource *r = wl_resource_create(peer, &wl_data_offer_interface, 3, 0);
    assert(r);
    wl_resource_set_implementation(r, &impl, NULL, NULL);
    wl_data_device_send_data_offer(device, r);
    wl_data_offer_send_offer(r, "text/plain");
    wl_data_offer_send_offer(r, mime);
    if (selection) wl_data_device_send_selection(device, r);
    else {
        wl_data_offer_send_source_actions(r, WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY);
        wl_data_device_send_enter(device, 73, surface, 0, 0, r);
    }
    dispatch();
}

static void begin_transfer(void) {
    offer(PD_MIME, false);
    assert(tick() == -3);
    dispatch(); // negotiate copy
    wl_data_device_send_drop(device);
    wl_data_device_send_leave(device);
    dispatch();
    serve();
    assert(writer >= 0 && tick() == 0);
}

static void end_write(void) {
    close(writer);
    writer = -1;
}

static void test_wayland(void) {
    int sockets[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets) == 0);
    server = wl_display_create();
    assert(server);
    peer = wl_client_create(server, sockets[0]);
    assert(peer);
    assert(wl_global_create(server, &wl_surface_interface, 1, (void *)&wl_surface_interface, bind_object));
    assert(wl_global_create(server, &wl_data_device_interface, 3, (void *)&wl_data_device_interface, bind_object));
    viewer.kind = UI_SURFACE_WAYLAND;
    viewer.wl_dpy = wl_display_connect_to_fd(sockets[1]);
    assert(viewer.wl_dpy && tick() == -2);
    state = wl_clip_acquire(&viewer);
    static const struct wl_registry_listener reg = { .global = bind_global };
    struct wl_registry *registry = wl_display_get_registry(viewer.wl_dpy);
    assert(wl_registry_add_listener(registry, &reg, NULL) == 0);
    dispatch();
    serve();
    assert(surface && device);
    offer(PD_MIME, false); // disabled
    serve();
    assert(refused == 1);
    assert(tick() == 0);
    dispatch(); // registration barrier
    offer(PD_MIME, true);
    struct wl_data_offer *clipboard = state->sel_offer;
    assert(clipboard && !strcmp(state->sel_mime, "text/plain") && tick() == 0);
    offer("text/html", false);
    serve();
    assert(refused == 2 && !accepted && writer < 0);
    begin_transfer();
    assert(accepted == 1);
    assert(write(writer, batch, 7) == 7 && tick() == 0);
    assert(write(writer, batch + 7, sizeof batch - 8) == sizeof batch - 8);
    end_write();
    assert(tick() == sizeof batch - 1 && !memcmp(output, batch, sizeof batch - 1));
    serve();
    assert(finishes == 1 && tick() == 0 && state->sel_offer == clipboard);

    for (int extra = 0; extra <= 1; ++extra) {
        begin_transfer();
        for (size_t i = 0; i < PD_LIMIT; i += 4096) {
            assert(write(writer, output, 4096) == 4096);
            assert(tick() == 0);
        }
        if (extra) assert(write(writer, "x", 1) == 1);
        end_write();
        assert(tick() == (extra ? -1 : PD_LIMIT) && tick() == 0);
        serve();
        assert(finishes == 2);
    }

    begin_transfer();
    assert(write(writer, batch, sizeof batch - 1) == sizeof batch - 1);
    disable();
    end_write();
    assert(tick() == 0);
    dispatch();
    assert(tick() == 0 && finishes == 2 && state->sel_offer == clipboard);
    disable();
    wl_clip_release(&viewer);
    wl_proxy_destroy((struct wl_proxy *)viewer.wl_surf);
    wl_registry_destroy(registry);
    wl_display_disconnect(viewer.wl_dpy);
    wl_display_destroy_clients(server);
    wl_display_destroy(server);
    puts("Wayland passed: clipboard isolation, copy, partial reads, leave, 1 MiB limit, overflow, reconnect");
}
