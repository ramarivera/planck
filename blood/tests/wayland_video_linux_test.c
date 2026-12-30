// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// scripts/build-blood-gui-linux.sh --test-wayland_video. A private libwayland
// server on a socket pair plays the compositor: it takes or refuses buffers,
// releases them and says when a picture was seen. No display is touched.
#include "../pkg/decode_vaapi/wayland_video.c"
#undef NDEBUG
#include <assert.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <sys/socket.h>
#include <wayland-server.h>

enum { NV12 = 0x3231564e, P010 = FOURCC_P010, XRGB = FOURCC_XRGB };
static const uint64_t TILED = 0x0200000018601b04, UNSAID = 0x00ffffffffffffff; // DRM_FORMAT_MOD_INVALID

static struct wl_display *server;
static struct wl_client *peer;
static atomic_bool stop, refuse;
static bool colours_offered = true, dmabuf_offered = true, shm_yuv = true, unsaid = false;
static bool manager_offered = true, gamma_offered = true, description_works = true;

// What the compositor saw. Read only between fences.
static struct {
    int synced, commits_synced, surfaces, commits, buffers, buffers_gone, coefficients, planes, described, described_at;
    int32_t width, height, x, y;
    uint32_t fourcc;
    struct wl_resource *front, *view, *sub, *attached, *shown, *feedback[8];
    int feedbacks;
    struct { int32_t bytes, offset, width, height, stride; uint32_t format; } memory;
} seen;

static void gone(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }

static void s_attach(struct wl_client *c, struct wl_resource *r, struct wl_resource *b, int32_t x, int32_t y) {
    (void)c; (void)x; (void)y;
    if (r == seen.front) seen.attached = b;
}
static void s_damage(struct wl_client *c, struct wl_resource *r, int32_t x, int32_t y, int32_t w, int32_t h) {
    (void)c; (void)r; (void)x; (void)y; (void)w; (void)h;
}
static void s_region(struct wl_client *c, struct wl_resource *r, struct wl_resource *g) { (void)c; (void)r; (void)g; }
// Like a real one, it gives a buffer back once the next has replaced it.
static void s_commit(struct wl_client *c, struct wl_resource *r) {
    (void)c;
    if (r != seen.front) return;
    seen.commits++;
    if (seen.synced == 2) seen.commits_synced++;
    if (seen.shown && seen.shown != seen.attached) wl_buffer_send_release(seen.shown);
    seen.shown = seen.attached;
}
static const struct wl_surface_interface surface_impl = {
    .destroy = gone, .attach = s_attach, .damage = s_damage, .set_opaque_region = s_region,
    .set_input_region = s_region, .commit = s_commit, .damage_buffer = s_damage};
static void r_add(struct wl_client *c, struct wl_resource *r, int32_t x, int32_t y, int32_t w, int32_t h) {
    (void)c; (void)r; (void)x; (void)y; (void)w; (void)h;
}
static const struct wl_region_interface region_impl = {.destroy = gone, .add = r_add, .subtract = r_add};
static void c_surface(struct wl_client *c, struct wl_resource *r, uint32_t id) {
    (void)r;
    struct wl_resource *s = wl_resource_create(c, &wl_surface_interface, 4, id);
    wl_resource_set_implementation(s, &surface_impl, NULL, NULL);
    seen.front = s; // the backdrop comes first, the picture second
    seen.surfaces++;
}
static void c_region(struct wl_client *c, struct wl_resource *r, uint32_t id) {
    (void)r;
    wl_resource_set_implementation(wl_resource_create(c, &wl_region_interface, 1, id), &region_impl, NULL, NULL);
}
static const struct wl_compositor_interface compositor_impl = {.create_surface = c_surface, .create_region = c_region};

static void sub_position(struct wl_client *c, struct wl_resource *r, int32_t x, int32_t y) {
    (void)c;
    if (r == seen.sub) { seen.x = x; seen.y = y; }
}
static void sub_order(struct wl_client *c, struct wl_resource *r, struct wl_resource *s) { (void)c; (void)r; (void)s; }
static void sub_sync(struct wl_client *c, struct wl_resource *r) { (void)c; (void)r; seen.synced++; }
static void sub_desync(struct wl_client *c, struct wl_resource *r) { (void)c; (void)r; if (seen.synced) seen.synced--; }
static const struct wl_subsurface_interface sub_impl = {.destroy = gone, .set_position = sub_position,
    .place_above = sub_order, .place_below = sub_order, .set_sync = sub_sync, .set_desync = sub_desync};
static void sc_get(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *s, struct wl_resource *p) {
    (void)r; (void)s; (void)p;
    seen.sub = wl_resource_create(c, &wl_subsurface_interface, 1, id);
    wl_resource_set_implementation(seen.sub, &sub_impl, NULL, NULL);
}
static const struct wl_subcompositor_interface subcompositor_impl = {.destroy = gone, .get_subsurface = sc_get};

static const struct wl_buffer_interface buffer_impl = {.destroy = gone};
static void buffer_gone(struct wl_resource *r) {
    seen.buffers_gone++;
    if (seen.shown == r) seen.shown = NULL;
    if (seen.attached == r) seen.attached = NULL;
}
static void pool_buffer(struct wl_client *c, struct wl_resource *r, uint32_t id, int32_t o, int32_t w, int32_t h, int32_t s, uint32_t f) {
    (void)r;
    if (w > 1) { // not the backdrop
        seen.memory.offset = o; seen.memory.width = w; seen.memory.height = h; seen.memory.stride = s; seen.memory.format = f;
        seen.buffers++;
    }
    wl_resource_set_implementation(wl_resource_create(c, &wl_buffer_interface, 1, id), &buffer_impl, NULL, w > 1 ? buffer_gone : NULL);
}
static void pool_resize(struct wl_client *c, struct wl_resource *r, int32_t n) { (void)c; (void)r; (void)n; }
static const struct wl_shm_pool_interface pool_impl = {.create_buffer = pool_buffer, .destroy = gone, .resize = pool_resize};
static void shm_pool(struct wl_client *c, struct wl_resource *r, uint32_t id, int32_t fd, int32_t n) {
    (void)r;
    seen.memory.bytes = n;
    close(fd);
    wl_resource_set_implementation(wl_resource_create(c, &wl_shm_pool_interface, 1, id), &pool_impl, NULL, NULL);
}
static const struct wl_shm_interface shm_impl = {.create_pool = shm_pool};

// The five extensions have no generated server types here: plain tables, in
// the order of wayland_protocols.h.
typedef void (*fn)(void);
static void view_source(struct wl_client *c, struct wl_resource *r, wl_fixed_t x, wl_fixed_t y, wl_fixed_t w, wl_fixed_t h) {
    (void)c; (void)r; (void)x; (void)y; (void)w; (void)h;
}
static void view_size(struct wl_client *c, struct wl_resource *r, int32_t w, int32_t h) {
    (void)c;
    if (r == seen.view) { seen.width = w; seen.height = h; }
}
static const fn view_impl[] = {(fn)gone, (fn)view_source, (fn)view_size};
static void get_view(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *s) {
    (void)r; (void)s;
    seen.view = wl_resource_create(c, &wv_viewport, 1, id);
    wl_resource_set_implementation(seen.view, view_impl, NULL, NULL);
}
static const fn viewporter_impl[] = {(fn)gone, (fn)get_view};

static void ask_feedback(struct wl_client *c, struct wl_resource *r, struct wl_resource *s, uint32_t id) {
    (void)r;
    assert(s == seen.front && seen.feedbacks < 8);
    seen.feedback[seen.feedbacks++] = wl_resource_create(c, &wv_feedback, 1, id);
}
static const fn presentation_impl[] = {(fn)gone, (fn)ask_feedback};

static void params_add(struct wl_client *c, struct wl_resource *r, int32_t fd, uint32_t i, uint32_t o, uint32_t p, uint32_t hi, uint32_t lo) {
    (void)c; (void)r; (void)o;
    assert(fcntl(fd, F_GETFD) >= 0 && p == 2048 && (((uint64_t)hi << 32 | lo) == TILED || ((uint64_t)hi << 32 | lo) == UNSAID));
    assert((int)i == seen.planes);
    seen.planes++;
    close(fd);
}
static void params_create(struct wl_client *c, struct wl_resource *r, int32_t w, int32_t h, uint32_t fourcc, uint32_t flags) {
    assert(w > 0 && h > 0 && flags == 0);
    seen.fourcc = fourcc;
    if (atomic_load(&refuse)) { wl_resource_post_event(r, 1); return; }
    struct wl_resource *b = wl_resource_create(c, &wl_buffer_interface, 1, 0);
    wl_resource_set_implementation(b, &buffer_impl, NULL, buffer_gone);
    seen.buffers++;
    wl_resource_post_event(r, 0, b);
}
static const fn params_impl[] = {(fn)gone, (fn)params_add, (fn)params_create};
static void get_params(struct wl_client *c, struct wl_resource *r, uint32_t id) {
    (void)r;
    seen.planes = 0;
    wl_resource_set_implementation(wl_resource_create(c, &wv_params, 3, id), params_impl, NULL, NULL);
}
static const fn dmabuf_impl[] = {(fn)gone, (fn)get_params};

static void colour_alpha(struct wl_client *c, struct wl_resource *r, uint32_t m) { (void)c; (void)r; (void)m; }
static void colour_set(struct wl_client *c, struct wl_resource *r, uint32_t k, uint32_t range) {
    (void)c; (void)r;
    assert(k == COEFFICIENTS_BT709 && range == RANGE_LIMITED);
    seen.coefficients++;
}
static const fn colour_impl[] = {(fn)gone, (fn)colour_alpha, (fn)colour_set, (fn)colour_alpha};
static void get_colour(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *s) {
    (void)r;
    assert(s == seen.front);
    wl_resource_set_implementation(wl_resource_create(c, &wv_colour, 1, id), colour_impl, NULL, NULL);
}
static const fn colours_impl[] = {(fn)gone, (fn)get_colour};

static void creator_value(struct wl_client *c, struct wl_resource *r, uint32_t n) { (void)c; (void)r; (void)n; }
static void creator_curve(struct wl_client *c, struct wl_resource *r, uint32_t n) { (void)c; (void)r; assert(n == CURVE_GAMMA22); }
static void creator_primaries(struct wl_client *c, struct wl_resource *r, uint32_t n) { (void)c; (void)r; assert(n == PRIMARIES_SRGB); }
static const fn description_impl[] = {(fn)gone};
static void creator_create(struct wl_client *c, struct wl_resource *r, uint32_t id) {
    struct wl_resource *d = wl_resource_create(c, &wv_description, 1, id);
    wl_resource_set_implementation(d, description_impl, NULL, NULL);
    wl_resource_destroy(r);
    if (description_works) wl_resource_post_event(d, 1, 1u); else wl_resource_post_event(d, 0, 0u, "no");
}
static const fn creator_impl[] = {(fn)creator_create, (fn)creator_curve, (fn)creator_value, (fn)creator_primaries};
static void managed_describe(struct wl_client *c, struct wl_resource *r, struct wl_resource *d, uint32_t intent) {
    (void)c; (void)r;
    assert(d && intent == INTENT_PERCEPTUAL);
    seen.described++;
    seen.described_at = seen.commits;
}
static const fn managed_impl[] = {(fn)gone, (fn)managed_describe};
static void get_managed(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *s) {
    (void)r;
    assert(s == seen.front);
    wl_resource_set_implementation(wl_resource_create(c, &wv_managed, 1, id), managed_impl, NULL, NULL);
}
static void get_creator(struct wl_client *c, struct wl_resource *r, uint32_t id) {
    (void)r;
    wl_resource_set_implementation(wl_resource_create(c, &wv_creator, 1, id), creator_impl, NULL, NULL);
}
static const fn manager_impl[] = {(fn)gone, NULL, (fn)get_managed, NULL, NULL, (fn)get_creator};

static void bind_global(struct wl_client *c, void *data, uint32_t version, uint32_t id) {
    const struct wl_interface *i = data;
    struct wl_resource *r = wl_resource_create(c, i, (int)version, id);
    const void *impl = i == &wl_compositor_interface ? (const void *)&compositor_impl
        : i == &wl_subcompositor_interface ? (const void *)&subcompositor_impl
        : i == &wl_shm_interface ? (const void *)&shm_impl : i == &wv_viewporter ? (const void *)viewporter_impl
        : i == &wv_presentation ? (const void *)presentation_impl : i == &wv_dmabuf ? (const void *)dmabuf_impl
        : i == &wv_manager ? (const void *)manager_impl
        : (const void *)colours_impl;
    wl_resource_set_implementation(r, impl, NULL, NULL);
    if (i == &wv_presentation) wl_resource_post_event(r, 0, (uint32_t)CLOCK_MONOTONIC);
    if (i == &wl_shm_interface) {
        wl_shm_send_format(r, WL_SHM_FORMAT_XRGB8888);
        if (shm_yuv) wl_shm_send_format(r, NV12);
    }
    if (i == &wv_dmabuf) {
        wl_resource_post_event(r, 1, (uint32_t)NV12, (uint32_t)(TILED >> 32), (uint32_t)TILED);
        wl_resource_post_event(r, 1, (uint32_t)P010, (uint32_t)(TILED >> 32), (uint32_t)TILED);
        wl_resource_post_event(r, 1, (uint32_t)XRGB, (uint32_t)(TILED >> 32), (uint32_t)TILED);
        if (unsaid) wl_resource_post_event(r, 1, (uint32_t)NV12, (uint32_t)(UNSAID >> 32), (uint32_t)UNSAID);
    }
    if (i == &wv_colours) {
        wl_resource_post_event(r, 1, (uint32_t)COEFFICIENTS_BT709, (uint32_t)RANGE_LIMITED);
        wl_resource_post_event(r, 2);
    }
    if (i == &wv_manager) {
        wl_resource_post_event(r, 0, (uint32_t)INTENT_PERCEPTUAL);
        wl_resource_post_event(r, 1, (uint32_t)FEATURE_PARAMETRIC);
        if (gamma_offered) wl_resource_post_event(r, 2, (uint32_t)CURVE_GAMMA22);
        wl_resource_post_event(r, 3, (uint32_t)PRIMARIES_SRGB);
        wl_resource_post_event(r, 4);
    }
}

static void *serve(void *arg) {
    (void)arg;
    while (!atomic_load(&stop)) {
        wl_event_loop_dispatch(wl_display_get_event_loop(server), 5);
        wl_display_flush_clients(server);
    }
    return NULL;
}

static int32_t window_w = 1280, window_h = 800;
static bool window_there = true;
static int see_through;
static bool size(void *shell, int32_t *w, int32_t *h) { (void)shell; *w = window_w; *h = window_h; return window_there; }
static bool see(void *shell, bool on) { (void)shell; see_through += on ? 1 : -1; return true; }

typedef struct { struct wl_display *client; PlanckWaylandWindow window; pthread_t thread; } Fixture;

static void start(Fixture *f) {
    int s[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, s) == 0);
    memset(&seen, 0, sizeof seen);
    atomic_store(&stop, false);
    server = wl_display_create();
    peer = wl_client_create(server, s[0]);
    const struct wl_interface *globals[] = {&wl_compositor_interface, &wl_subcompositor_interface, &wl_shm_interface,
        &wv_viewporter, &wv_presentation, dmabuf_offered ? &wv_dmabuf : NULL, colours_offered ? &wv_colours : NULL,
        manager_offered ? &wv_manager : NULL};
    const int versions[] = {4, 1, 1, 1, 1, 3, 1, 1};
    for (int i = 0; i < 8; i++) {
        if (globals[i]) wl_global_create(server, globals[i], versions[i], (void *)(uintptr_t)globals[i], bind_global);
    }
    pthread_create(&f->thread, NULL, serve, NULL);
    f->client = wl_display_connect_to_fd(s[1]);
    // Stands in for the toolkit's own surface.
    struct wl_registry *r = wl_display_get_registry(f->client);
    static Video own;
    own = (Video){0};
    wl_registry_add_listener(r, &registry_events, &own);
    assert(wl_display_roundtrip(f->client) >= 0 && own.compositor);
    f->window = (PlanckWaylandWindow){f->client, wl_compositor_create_surface(own.compositor), NULL, size, see};
    window_w = 1280; window_h = 800; window_there = true;
}

static void end(Fixture *f) {
    atomic_store(&stop, true);
    pthread_join(f->thread, NULL);
    wl_display_disconnect(f->client);
    wl_display_destroy_clients(server);
    wl_display_destroy(server);
    assert(see_through == 0);
}

// Everything sent so far was handled, and every answer has arrived.
static void fence(Fixture *f) { assert(wl_display_roundtrip(f->client) >= 0); }

static int32_t show(uint64_t v, uint32_t fourcc, uint32_t w, uint32_t h, uint64_t serial, int64_t tag) {
    int fd = open("/dev/null", O_RDONLY | O_CLOEXEC);
    int32_t fds[4] = {fd, fd, -1, -1};
    uint32_t offsets[4] = {0, 2048 * h}, pitches[4] = {2048, 2048};
    int32_t rc = planck_wayvideo_present(v, fourcc, TILED, w, h, fourcc == XRGB ? 1 : 2, fds, 4, offsets, 4, pitches, 4, serial, tag);
    close(fd);
    return rc;
}

static void seen_at(int i, int64_t at) {
    wl_resource_post_event(seen.feedback[i], 1, 0u, (uint32_t)(at / 1000000000), (uint32_t)(at % 1000000000), 16666667u, 0u, 0u, 0u);
    wl_resource_destroy(seen.feedback[i]);
}

static void test_pictures(void) {
    Fixture f;
    start(&f);
    uint8_t why[128] = {0};
    uint64_t v = planck_wayvideo_open((uint64_t)(uintptr_t)&f.window, why, sizeof why);
    assert(v && see_through == 1 && !why[0]);
    assert(planck_wayvideo_takes(v, NV12, TILED) && planck_wayvideo_takes(v, XRGB, TILED) && !planck_wayvideo_takes(v, NV12, 0));

    // Letterboxed in the middle, its colours named once.
    assert(show(v, NV12, 1920, 1080, 7, 41) == 0);
    fence(&f);
    assert(seen.surfaces == 3 && seen.commits == 1 && seen.buffers == 1 && seen.planes == 2 && seen.fourcc == NV12);
    assert(seen.width == 1280 && seen.height == 720 && seen.x == 0 && seen.y == 40 && seen.coefficients == 1);
    assert(planck_wayvideo_busy(v, 7) && !planck_wayvideo_busy(v, 8));

    // The next one frees the first. The same surface again needs no new buffer.
    assert(show(v, NV12, 1920, 1080, 8, 42) == 0);
    fence(&f);
    int64_t tag, sent, at, period;
    planck_wayvideo_read(v); // no poll needed: a burst reaps between pictures
    assert(!planck_wayvideo_busy(v, 7) && planck_wayvideo_busy(v, 8));
    assert(show(v, NV12, 1920, 1080, 7, 0) == 0);
    fence(&f);
    assert(seen.buffers == 2 && seen.feedbacks == 2 && seen.coefficients == 1);

    // The first was replaced unseen, the second reached the screen.
    atomic_store(&stop, true);
    pthread_join(f.thread, NULL);
    int64_t now = clock_ns(CLOCK_MONOTONIC);
    wl_resource_post_event(seen.feedback[0], 2);
    wl_resource_destroy(seen.feedback[0]);
    seen_at(1, now);
    wl_display_flush_clients(server);
    atomic_store(&stop, false);
    pthread_create(&f.thread, NULL, serve, NULL);
    fence(&f);
    assert(planck_wayvideo_poll(v, &tag, &sent, &at, &period) == 1 && tag == 41 && at == 0);
    assert(planck_wayvideo_poll(v, &tag, &sent, &at, &period) == 1 && tag == 42 && at == now && period == 16666667 && sent > 0 && sent <= now);
    assert(planck_wayvideo_poll(v, &tag, &sent, &at, &period) == 0);

    // A held picture follows the window without a new frame.
    window_w = 2560; window_h = 1080;
    int commits = seen.commits;
    planck_wayvideo_poll(v, &tag, &sent, &at, &period);
    fence(&f);
    assert(seen.commits == commits + 1 && seen.width == 1920 && seen.height == 1080 && seen.x == 320 && seen.y == 0);

    // A new decoder: the picture on screen outlives the old one's buffers.
    planck_wayvideo_forget(v);
    fence(&f);
    assert(seen.buffers_gone == 1 && seen.shown);
    assert(show(v, XRGB, 1280, 1080, 7, 0) == 0); // the same name, another surface
    fence(&f);
    assert(seen.buffers == 3 && seen.width == 1280 && seen.x == 640);

    assert(show(v, XRGB, 1280, 1080, 7, 0) == 0);
    fence(&f);

    // Refused once, never asked again. The window lives on.
    atomic_store(&refuse, true);
    assert(show(v, XRGB, 1280, 1080, 99, 0) == 1);
    atomic_store(&refuse, false);
    assert(show(v, XRGB, 1280, 1080, 99, 0) == 1 && show(v, XRGB, 1280, 1080, 100, 0) == 0);
    fence(&f);

    // Nothing is sent to a window that is gone.
    window_there = false;
    assert(show(v, XRGB, 1280, 1080, 101, 0) == 1);
    planck_wayvideo_close(v);
    fence(&f);
    assert(seen.buffers == seen.buffers_gone);
    end(&f);
}

// A driver that does not name its layout is still a GPU's, not memory.
static void test_unsaid(void) {
    Fixture f;
    uint8_t why[128] = {0};
    start(&f);
    uint64_t v = planck_wayvideo_open((uint64_t)(uintptr_t)&f.window, why, sizeof why);
    assert(v && !planck_wayvideo_takes(v, NV12, UNSAID) && planck_wayvideo_takes(v, NV12, IN_MEMORY));
    planck_wayvideo_close(v);
    end(&f);
    unsaid = true;
    start(&f);
    v = planck_wayvideo_open((uint64_t)(uintptr_t)&f.window, why, sizeof why);
    assert(v && planck_wayvideo_takes(v, NV12, UNSAID));
    int fd = open("/dev/null", O_RDONLY | O_CLOEXEC);
    const int32_t fds[4] = {fd, fd, -1, -1};
    const uint32_t offsets[4] = {0, 2048 * 180}, pitches[4] = {2048, 2048};
    assert(planck_wayvideo_present(v, NV12, UNSAID, 320, 180, 2, fds, 4, offsets, 4, pitches, 4, 5, 0) == 0);
    fence(&f);
    assert(seen.planes == 2 && seen.buffers == 1 && seen.memory.width == 0);
    close(fd);
    planck_wayvideo_close(v);
    end(&f);
    unsaid = false;
}

// A decoder that leaves its pictures in memory shares that memory.
static void test_memory(void) {
    Fixture f;
    uint8_t why[128] = {0};
    dmabuf_offered = false; // which this needs nothing of
    start(&f);
    uint64_t v = planck_wayvideo_open((uint64_t)(uintptr_t)&f.window, why, sizeof why);
    assert(v && planck_wayvideo_takes(v, NV12, IN_MEMORY) && planck_wayvideo_takes(v, XRGB, IN_MEMORY));
    assert(!planck_wayvideo_takes(v, FOURCC_P010, IN_MEMORY) && !planck_wayvideo_takes(v, NV12, TILED) && !planck_wayvideo_takes(v, XRGB, TILED));
    int fd = memfd_create("test", MFD_CLOEXEC);
    assert(ftruncate(fd, 2048 * 270) == 0);
    const int32_t fds[4] = {fd, fd, -1, -1};
    uint32_t offsets[4] = {0, 2048 * 180}, pitches[4] = {2048, 2048};
    assert(planck_wayvideo_present(v, NV12, IN_MEMORY, 320, 180, 2, fds, 4, offsets, 4, pitches, 4, 5, 0) == 0);
    fence(&f);
    assert(seen.buffers == 1 && seen.memory.bytes == 2048 * 270 && seen.memory.format == NV12 && seen.memory.stride == 2048);
    assert(seen.memory.width == 320 && seen.memory.height == 180 && seen.coefficients == 1 && seen.commits == 1);
    // The next picture in the same memory needs no new buffer.
    assert(planck_wayvideo_present(v, NV12, IN_MEMORY, 320, 180, 2, fds, 4, offsets, 4, pitches, 4, 5, 0) == 0);
    fence(&f);
    assert(seen.buffers == 1 && seen.commits == 2);
    // RGB has a name of its own in wl_shm.
    assert(planck_wayvideo_present(v, XRGB, IN_MEMORY, 320, 180, 1, fds, 4, offsets, 4, pitches, 4, 6, 0) == 0);
    fence(&f);
    assert(seen.memory.format == WL_SHM_FORMAT_XRGB8888 && seen.memory.bytes == 2048 * 180);
    // Chroma anywhere else is nothing wl_shm can say.
    offsets[1] += 2048;
    assert(planck_wayvideo_present(v, NV12, IN_MEMORY, 320, 180, 2, fds, 4, offsets, 4, pitches, 4, 7, 0) == 1);
    close(fd);
    planck_wayvideo_close(v);
    fence(&f);
    assert(seen.buffers == seen.buffers_gone);
    end(&f);
    shm_yuv = false;
    start(&f);
    v = planck_wayvideo_open((uint64_t)(uintptr_t)&f.window, why, sizeof why);
    assert(v && !planck_wayvideo_takes(v, NV12, IN_MEMORY) && planck_wayvideo_takes(v, XRGB, IN_MEMORY));
    planck_wayvideo_close(v);
    end(&f);
    shm_yuv = dmabuf_offered = true;
}

// A compositor may take 10 bits for HDR10. It is told they are SDR with the
// first such picture, or never gets one.
static void test_ten_bits(void) {
    Fixture f;
    uint8_t why[128] = {0};
    start(&f);
    uint64_t v = planck_wayvideo_open((uint64_t)(uintptr_t)&f.window, why, sizeof why);
    assert(v && planck_wayvideo_takes(v, P010, TILED));
    assert(show(v, NV12, 1920, 1080, 7, 0) == 0);
    fence(&f);
    assert(seen.commits == 1 && seen.described == 0);
    assert(show(v, P010, 1920, 1080, 8, 0) == 0 && show(v, P010, 1920, 1080, 9, 0) == 0);
    fence(&f);
    assert(seen.commits == 3 && seen.fourcc == P010 && seen.described == 1 && seen.described_at == 1 && seen.coefficients == 1);
    planck_wayvideo_close(v);
    fence(&f);
    assert(seen.buffers == seen.buffers_gone);
    end(&f);
    bool *const missing[] = {&manager_offered, &gamma_offered, &description_works};
    for (int i = 0; i < 3; i++) {
        *missing[i] = false;
        start(&f);
        v = planck_wayvideo_open((uint64_t)(uintptr_t)&f.window, why, sizeof why);
        assert(v && !planck_wayvideo_takes(v, P010, TILED) && planck_wayvideo_takes(v, NV12, TILED) && planck_wayvideo_takes(v, XRGB, TILED));
        planck_wayvideo_close(v);
        end(&f);
        *missing[i] = true;
    }
}

static void test_fallbacks(void) {
    Fixture f;
    uint8_t why[128] = {0};
    assert(!planck_wayvideo_open(0, why, sizeof why) && strstr((char *)why, "Wayland"));
    // Without a way to name the colours only RGB goes through.
    colours_offered = false;
    start(&f);
    uint64_t v = planck_wayvideo_open((uint64_t)(uintptr_t)&f.window, why, sizeof why);
    assert(v && !planck_wayvideo_takes(v, NV12, TILED) && planck_wayvideo_takes(v, XRGB, TILED) && !planck_wayvideo_takes(v, NV12, IN_MEMORY));
    planck_wayvideo_close(v);
    end(&f);
}

int main(void) {
    alarm(20);
    test_pictures();
    test_unsaid();
    test_memory();
    test_ten_bits();
    test_fallbacks();
    puts("ok: wayland video");
    return 0;
}
