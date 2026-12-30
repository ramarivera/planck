// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// Port of third_party/mygo/gpusurface/wayland_linux.go. The decoder's own
// surface goes to the compositor as a DMA-BUF, in a subsurface under the
// window, so no pixel passes through the CPU. A black backdrop fills the bars.
// Everything runs on the stream's thread, on an event queue of its own. The
// window belongs to another (video_linux.h).
#ifdef __linux__
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include "wayland_protocols.h"
#include "wayland_window.h"

#ifndef MFD_CLOEXEC
#define MFD_CLOEXEC 1u
#endif
extern int memfd_create(const char *name, unsigned flags);

// Stands for a picture in a memfd rather than on the GPU. No driver has a
// layout by this name. DRM_FORMAT_MOD_INVALID is one: the GPU knows, unsaid.
#define IN_MEMORY 0xffffffffffffffffull

enum { MAX_IMPORTS = 64, MAX_EVENTS = 64, MAX_MODIFIERS = 512, FOURCC_XRGB = 0x34325258,
    FOURCC_NV12 = 0x3231564e, FOURCC_P010 = 0x30313050 };

typedef struct {
    uint64_t serial;
    struct wl_buffer *buffer; // NULL when the compositor refused it
    bool busy, stale;
} Import;

typedef struct {
    int64_t tag, submitted, presented; // presented is 0 for a picture nobody saw
    int64_t refresh; // the display's period then, 0 when it varies
} Shown;

typedef struct Feedback {
    struct Feedback *next;
    struct Video *video;
    struct wl_proxy *proxy;
    int64_t tag, submitted;
} Feedback;

typedef struct Video {
    PlanckWaylandWindow *window;
    struct wl_display *display;
    struct wl_event_queue *queue;
    struct wl_registry *registry;
    struct wl_compositor *compositor;
    struct wl_subcompositor *subcompositor;
    struct wl_shm *shm;
    struct wl_proxy *viewporter, *dmabuf, *presentation, *colours, *colour;
    struct wl_proxy *manager, *managed, *sdr; // sdr describes what an SDR stream's 10 bits are
    struct wl_surface *back, *front;
    struct wl_subsurface *back_sub, *front_sub;
    struct wl_proxy *back_view, *front_view;
    struct wl_buffer *black;
    struct { uint32_t fourcc; uint64_t modifier; } modifiers[MAX_MODIFIERS];
    unsigned modifier_count;
    Import imports[MAX_IMPORTS];
    Import *current;
    Feedback *waiting;
    Shown events[MAX_EVENTS];
    unsigned first, count;
    int32_t area_w, area_h, picture_w, picture_h;
    clockid_t clock;
    bool bt709, told, transparent, shm_nv12, shm_p010, parametric, gamma22, srgb;
} Video;

static int64_t clock_ns(clockid_t id) {
    struct timespec t;
    clock_gettime(id, &t);
    return (int64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}

static void say(uint8_t *out, size_t cap, const char *why) {
    if (!cap) return;
    size_t n = strnlen(why, cap - 1);
    memcpy(out, why, n);
    out[n] = 0;
}

#define SEND(proxy, op, ...) wl_proxy_marshal_flags((struct wl_proxy *)(proxy), op, NULL, 1, 0, __VA_ARGS__)
static void drop(struct wl_proxy *p) {
    if (p) wl_proxy_marshal_flags(p, 0, NULL, wl_proxy_get_version(p), WL_MARSHAL_FLAG_DESTROY);
}

static void on_modifier(void *data, struct wl_proxy *p, uint32_t fourcc, uint32_t hi, uint32_t lo) {
    (void)p;
    Video *v = data;
    if (v->modifier_count == MAX_MODIFIERS) return;
    v->modifiers[v->modifier_count].fourcc = fourcc;
    v->modifiers[v->modifier_count++].modifier = (uint64_t)hi << 32 | lo;
}
static void on_shm_format(void *data, struct wl_shm *shm, uint32_t fourcc) {
    (void)shm;
    if (fourcc == FOURCC_NV12) ((Video *)data)->shm_nv12 = true;
    if (fourcc == FOURCC_P010) ((Video *)data)->shm_p010 = true;
}
static const struct wl_shm_listener shm_events = {on_shm_format};
static void on_format(void *data, struct wl_proxy *p, uint32_t fourcc) { (void)data; (void)p; (void)fourcc; }
static void (*const dmabuf_events[])(void) = {(void (*)(void))on_format, (void (*)(void))on_modifier};

static void on_clock(void *data, struct wl_proxy *p, uint32_t id) { (void)p; ((Video *)data)->clock = (clockid_t)id; }
static void (*const presentation_events[])(void) = {(void (*)(void))on_clock};

static void on_alpha(void *data, struct wl_proxy *p, uint32_t mode) { (void)data; (void)p; (void)mode; }
static void on_coefficients(void *data, struct wl_proxy *p, uint32_t coefficients, uint32_t range) {
    (void)p;
    if (coefficients == COEFFICIENTS_BT709 && range == RANGE_LIMITED) ((Video *)data)->bt709 = true;
}
static void on_colours_done(void *data, struct wl_proxy *p) { (void)data; (void)p; }
static void (*const colours_events[])(void) = {
    (void (*)(void))on_alpha, (void (*)(void))on_coefficients, (void (*)(void))on_colours_done};

static void on_intent(void *data, struct wl_proxy *p, uint32_t intent) { (void)data; (void)p; (void)intent; }
static void on_feature(void *data, struct wl_proxy *p, uint32_t feature) {
    (void)p;
    if (feature == FEATURE_PARAMETRIC) ((Video *)data)->parametric = true;
}
static void on_curve(void *data, struct wl_proxy *p, uint32_t curve) {
    (void)p;
    if (curve == CURVE_GAMMA22) ((Video *)data)->gamma22 = true;
}
static void on_primaries(void *data, struct wl_proxy *p, uint32_t primaries) {
    (void)p;
    if (primaries == PRIMARIES_SRGB) ((Video *)data)->srgb = true;
}
static void (*const manager_events[])(void) = {(void (*)(void))on_intent, (void (*)(void))on_feature,
    (void (*)(void))on_curve, (void (*)(void))on_primaries, (void (*)(void))on_colours_done};

static void listen_to(struct wl_proxy *p, void (*const *events)(void), void *data) {
    wl_proxy_add_listener(p, (void (**)(void))(uintptr_t)events, data);
}

static void on_global(void *data, struct wl_registry *r, uint32_t name, const char *iface, uint32_t version) {
    Video *v = data;
    if (!strcmp(iface, "wl_compositor") && version >= 4 && !v->compositor) {
        v->compositor = wl_registry_bind(r, name, &wl_compositor_interface, 4);
    } else if (!strcmp(iface, "wl_subcompositor") && !v->subcompositor) {
        v->subcompositor = wl_registry_bind(r, name, &wl_subcompositor_interface, 1);
    } else if (!strcmp(iface, "wl_shm") && !v->shm) {
        v->shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
        if (v->shm) wl_shm_add_listener(v->shm, &shm_events, v);
    } else if (!strcmp(iface, wv_viewporter.name) && !v->viewporter) {
        v->viewporter = wl_registry_bind(r, name, &wv_viewporter, 1);
    } else if (!strcmp(iface, wv_dmabuf.name) && version >= 3 && !v->dmabuf) {
        v->dmabuf = wl_registry_bind(r, name, &wv_dmabuf, 3);
        if (v->dmabuf) listen_to(v->dmabuf, dmabuf_events, v);
    } else if (!strcmp(iface, wv_presentation.name) && !v->presentation) {
        v->presentation = wl_registry_bind(r, name, &wv_presentation, 1);
        if (v->presentation) listen_to(v->presentation, presentation_events, v);
    } else if (!strcmp(iface, wv_colours.name) && !v->colours) {
        v->colours = wl_registry_bind(r, name, &wv_colours, 1);
        if (v->colours) listen_to(v->colours, colours_events, v);
    } else if (!strcmp(iface, wv_manager.name) && !v->manager) {
        v->manager = wl_registry_bind(r, name, &wv_manager, 1);
        if (v->manager) listen_to(v->manager, manager_events, v);
    }
}
static void on_global_gone(void *data, struct wl_registry *r, uint32_t name) { (void)data; (void)r; (void)name; }
static const struct wl_registry_listener registry_events = {on_global, on_global_gone};

static void on_release(void *data, struct wl_buffer *b) {
    Video *v = data;
    for (unsigned i = 0; i < MAX_IMPORTS; i++) {
        Import *m = &v->imports[i];
        if (m->buffer != b) continue;
        m->busy = false;
        if (m->stale && m != v->current) {
            wl_buffer_destroy(b);
            memset(m, 0, sizeof *m);
        }
    }
}
static const struct wl_buffer_listener buffer_events = {on_release};

static struct wl_surface *place(Video *v, struct wl_surface *parent, struct wl_subsurface **sub, struct wl_proxy **view) {
    struct wl_surface *s = wl_compositor_create_surface(v->compositor);
    if (!s) return NULL;
    *sub = wl_subcompositor_get_subsurface(v->subcompositor, s, parent);
    *view = wl_proxy_marshal_flags(v->viewporter, VIEWPORTER_GET, &wv_viewport, 1, 0, NULL, s);
    struct wl_region *none = wl_compositor_create_region(v->compositor);
    if (!*sub || !*view || !none) return s;
    wl_subsurface_set_desync(*sub);
    wl_surface_set_input_region(s, none);
    wl_region_destroy(none);
    return s;
}

// The backdrop is one black pixel, stretched.
static struct wl_buffer *black_pixel(Video *v) {
    static const uint32_t pixel = 0xff000000u;
    int fd = memfd_create("planck-video", MFD_CLOEXEC);
    if (fd < 0) return NULL;
    struct wl_buffer *b = NULL;
    if (write(fd, &pixel, sizeof pixel) == (ssize_t)sizeof pixel) {
        struct wl_shm_pool *pool = wl_shm_create_pool(v->shm, fd, sizeof pixel);
        b = pool ? wl_shm_pool_create_buffer(pool, 0, 1, 1, sizeof pixel, WL_SHM_FORMAT_XRGB8888) : NULL;
        if (pool) wl_shm_pool_destroy(pool);
    }
    close(fd);
    return b;
}

static void opaque(Video *v, struct wl_surface *s, int32_t w, int32_t h) {
    struct wl_region *r = wl_compositor_create_region(v->compositor);
    if (!r) return;
    wl_region_add(r, 0, 0, w, h);
    wl_surface_set_opaque_region(s, r);
    wl_region_destroy(r);
}

// Centres the picture in the window as large as it fits. The place takes
// effect with the backdrop's commit, the size with the picture's.
static void fit(Video *v) {
    int64_t aw = v->area_w, ah = v->area_h, pw = v->picture_w, ph = v->picture_h;
    int32_t w = (int32_t)aw, h = (int32_t)ah;
    if (pw * ah >= ph * aw) h = (int32_t)((aw * ph + pw / 2) / pw);
    else w = (int32_t)((ah * pw + ph / 2) / ph);
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    wl_subsurface_set_position(v->front_sub, (v->area_w - w) / 2, (v->area_h - h) / 2);
    SEND(v->front_view, VIEWPORT_SIZE, w, h);
    opaque(v, v->front, w, h);
}

// Follows the window's size. True when it moved the picture.
static bool layout(Video *v) {
    int32_t w = 0, h = 0;
    if (!v->window->size(v->window->shell, &w, &h) || w <= 0 || h <= 0) return false;
    if (w == v->area_w && h == v->area_h) return false;
    v->area_w = w;
    v->area_h = h;
    SEND(v->back_view, VIEWPORT_SIZE, w, h);
    opaque(v, v->back, w, h);
    if (v->picture_w > 0) fit(v);
    return true;
}

static bool lost(Video *v) {
    int32_t w, h;
    return !v->window->size(v->window->shell, &w, &h) || wl_display_get_error(v->display);
}

// Dispatches this queue until *done or a second has passed.
static bool wait_for(Video *v, const bool *done) {
    int64_t end = clock_ns(CLOCK_MONOTONIC) + 1000000000;
    while (!*done) {
        if (wl_display_prepare_read_queue(v->display, v->queue) != 0) {
            if (wl_display_dispatch_queue_pending(v->display, v->queue) < 0) return false;
            continue;
        }
        wl_display_flush(v->display);
        int64_t left = (end - clock_ns(CLOCK_MONOTONIC)) / 1000000;
        struct pollfd fd = {.fd = wl_display_get_fd(v->display), .events = POLLIN};
        int n = left > 0 ? poll(&fd, 1, (int)left) : 0;
        if (n <= 0) {
            wl_display_cancel_read(v->display);
            if (n < 0 && errno == EINTR) continue;
            return false;
        }
        if (wl_display_read_events(v->display) < 0 || wl_display_dispatch_queue_pending(v->display, v->queue) < 0) return false;
    }
    return true;
}

static void on_sync(void *data, struct wl_callback *c, uint32_t serial) { (void)c; (void)serial; *(bool *)data = true; }
static const struct wl_callback_listener sync_events = {on_sync};
static bool roundtrip(Video *v, struct wl_display *wrapped) {
    bool done = false;
    struct wl_callback *c = wl_display_sync(wrapped);
    if (!c) return false;
    wl_callback_add_listener(c, &sync_events, &done);
    bool ok = wait_for(v, &done);
    wl_callback_destroy(c);
    return ok;
}

typedef struct { bool done, ready; } Verdict;
static void on_description_failed(void *data, struct wl_proxy *p, uint32_t cause, const char *why) {
    (void)p; (void)cause; (void)why;
    *(Verdict *)data = (Verdict){true, false};
}
static void on_description_ready(void *data, struct wl_proxy *p, uint32_t identity) {
    (void)p; (void)identity;
    *(Verdict *)data = (Verdict){true, true};
}
static void (*const description_events[])(void) = {(void (*)(void))on_description_failed, (void (*)(void))on_description_ready};

// KWin takes every P010 surface for HDR10 until it is told otherwise. This
// says what SDR in 8 bits is anyway: sRGB's primaries, and a gamma of 2.2.
static struct wl_proxy *describe_sdr(Video *v) {
    if (!v->manager || !v->parametric || !v->gamma22 || !v->srgb) return NULL;
    struct wl_proxy *creator = wl_proxy_marshal_flags(v->manager, MANAGER_CREATOR, &wv_creator, 1, 0, NULL);
    if (!creator) return NULL;
    SEND(creator, CREATOR_CURVE, CURVE_GAMMA22);
    SEND(creator, CREATOR_PRIMARIES, PRIMARIES_SRGB);
    struct wl_proxy *sdr = wl_proxy_marshal_flags(creator, CREATOR_CREATE, &wv_description, 1, WL_MARSHAL_FLAG_DESTROY, NULL);
    if (!sdr) return NULL;
    Verdict verdict = {0};
    listen_to(sdr, description_events, &verdict);
    if (wait_for(v, &verdict.done) && verdict.ready) return sdr;
    drop(sdr);
    return NULL;
}

void planck_wayvideo_close(uint64_t handle) {
    Video *v = (Video *)(uintptr_t)handle;
    if (!v) return;
    while (v->waiting) {
        Feedback *f = v->waiting;
        v->waiting = f->next;
        wl_proxy_destroy(f->proxy);
        free(f);
    }
    drop(v->colour);
    drop(v->managed);
    drop(v->sdr);
    drop(v->front_view);
    if (v->front_sub) wl_subsurface_destroy(v->front_sub);
    if (v->front) wl_surface_destroy(v->front);
    drop(v->back_view);
    if (v->back_sub) wl_subsurface_destroy(v->back_sub);
    if (v->back) wl_surface_destroy(v->back);
    for (unsigned i = 0; i < MAX_IMPORTS; i++) if (v->imports[i].buffer) wl_buffer_destroy(v->imports[i].buffer);
    if (v->black) wl_buffer_destroy(v->black);
    drop(v->colours);
    drop(v->manager);
    drop(v->presentation);
    drop(v->dmabuf);
    drop(v->viewporter);
    if (v->shm) wl_shm_destroy(v->shm);
    if (v->subcompositor) wl_subcompositor_destroy(v->subcompositor);
    if (v->compositor) wl_compositor_destroy(v->compositor);
    if (v->registry) wl_registry_destroy(v->registry);
    if (v->transparent) v->window->see_through(v->window->shell, false);
    wl_display_flush(v->display);
    if (v->queue) wl_event_queue_destroy(v->queue);
    free(v);
}

uint64_t planck_wayvideo_open(uint64_t window, uint8_t *why, size_t cap) {
    PlanckWaylandWindow *w = (PlanckWaylandWindow *)(uintptr_t)window;
    if (!w || !w->display || !w->surface) {
        say(why, cap, "no Wayland window");
        return 0;
    }
    Video *v = calloc(1, sizeof *v);
    if (!v) return 0;
    v->window = w;
    v->display = w->display;
    v->clock = CLOCK_MONOTONIC;
    v->queue = wl_display_create_queue(v->display);
    struct wl_display *wrapped = v->queue ? wl_proxy_create_wrapper(v->display) : NULL;
    const char *problem = "the compositor did not answer";
    if (!wrapped) goto fail;
    wl_proxy_set_queue((struct wl_proxy *)wrapped, v->queue);
    v->registry = wl_display_get_registry(wrapped);
    if (v->registry) wl_registry_add_listener(v->registry, &registry_events, v);
    // The second answers what the globals bound in the first announce.
    bool answered = v->registry && roundtrip(v, wrapped) && roundtrip(v, wrapped);
    wl_proxy_wrapper_destroy(wrapped);
    if (!answered) goto fail;
    problem = "the compositor has no subsurfaces or wp_viewporter";
    if (!v->compositor || !v->subcompositor || !v->shm || !v->viewporter) goto fail;
    problem = "the compositor made no surface for the picture";
    v->back = place(v, w->surface, &v->back_sub, &v->back_view);
    if (!v->back || !v->back_sub || !v->back_view) goto fail;
    v->front = place(v, v->back, &v->front_sub, &v->front_view);
    v->black = black_pixel(v);
    if (!v->front || !v->front_sub || !v->front_view || !v->black) goto fail;
    if (v->colours && v->bt709) {
        v->colour = wl_proxy_marshal_flags(v->colours, COLOURS_GET, &wv_colour, 1, 0, NULL, v->front);
        v->sdr = describe_sdr(v);
    }
    wl_subsurface_place_below(v->back_sub, w->surface);
    wl_surface_attach(v->back, v->black, 0, 0);
    wl_surface_damage_buffer(v->back, 0, 0, 1, 1);
    wl_display_flush(v->display);
    // Last, for the window's next frame puts them where they were just asked to be.
    problem = "the window cannot show what is under it";
    if (!(v->transparent = w->see_through(w->shell, true))) goto fail;
    return (uint64_t)(uintptr_t)v;
fail:
    say(why, cap, problem);
    planck_wayvideo_close((uint64_t)(uintptr_t)v);
    return 0;
}

// Whether the compositor reads this layout, and in the stream's colours. One
// that cannot be told BT.709 may decode NV12 with another matrix, and may take
// 10 bits for HDR10.
int32_t planck_wayvideo_takes(uint64_t handle, uint32_t fourcc, uint64_t modifier) {
    const Video *v = (const Video *)(uintptr_t)handle;
    if (fourcc != FOURCC_XRGB && !v->colour) return 0;
    if (fourcc == FOURCC_P010 && !v->sdr) return 0;
    if (modifier == IN_MEMORY) {
        // Every compositor reads RGB from memory.
        return fourcc == FOURCC_XRGB || (fourcc == FOURCC_NV12 && v->shm_nv12) || (fourcc == FOURCC_P010 && v->shm_p010);
    }
    for (unsigned i = 0; i < v->modifier_count; i++) {
        if (v->modifiers[i].fourcc == fourcc && v->modifiers[i].modifier == modifier) return 1;
    }
    return 0;
}

typedef struct { struct wl_buffer *buffer; bool done; } Answer;
static void on_created(void *data, struct wl_proxy *p, struct wl_buffer *b) {
    (void)p;
    *(Answer *)data = (Answer){b, true};
}
static void on_failed(void *data, struct wl_proxy *p) { (void)p; ((Answer *)data)->done = true; }
static void (*const params_events[])(void) = {(void (*)(void))on_created, (void (*)(void))on_failed};

// Asks with create, not create_immed: refusing that one may end the
// connection, and the window with it.
static struct wl_buffer *import_planes(Video *v, uint32_t fourcc, uint64_t modifier, uint32_t w, uint32_t h,
    uint32_t planes, const int32_t *fds, const uint32_t *offsets, const uint32_t *pitches) {
    struct wl_proxy *p = wl_proxy_marshal_flags(v->dmabuf, DMABUF_PARAMS, &wv_params, 3, 0, NULL);
    if (!p) return NULL;
    Answer answer = {0};
    listen_to(p, params_events, &answer);
    for (uint32_t i = 0; i < planes; i++) {
        SEND(p, PARAMS_ADD, fds[i], i, offsets[i], pitches[i], (uint32_t)(modifier >> 32), (uint32_t)modifier);
    }
    SEND(p, PARAMS_CREATE, (int32_t)w, (int32_t)h, fourcc, 0u);
    wait_for(v, &answer.done);
    drop(p);
    if (answer.buffer) wl_buffer_add_listener(answer.buffer, &buffer_events, v);
    return answer.buffer;
}

// A memfd's picture, laid out as wl_shm has it: the chroma right after the
// luma, at its pitch. The compositor maps the memory and sees later pictures in it.
static struct wl_buffer *import_memory(Video *v, uint32_t fourcc, uint32_t w, uint32_t h,
    uint32_t planes, const int32_t *fds, const uint32_t *offsets, const uint32_t *pitches) {
    uint64_t rows = h;
    if (planes > 2) return NULL;
    if (planes == 2) {
        if (pitches[1] != pitches[0] || offsets[1] != (uint64_t)offsets[0] + (uint64_t)pitches[0] * h) return NULL;
        rows += (h + 1) / 2;
    }
    uint64_t size = offsets[0] + pitches[0] * rows;
    if (size > INT32_MAX) return NULL;
    struct wl_shm_pool *pool = wl_shm_create_pool(v->shm, fds[0], (int32_t)size);
    if (!pool) return NULL;
    uint32_t format = fourcc == FOURCC_XRGB ? WL_SHM_FORMAT_XRGB8888 : fourcc;
    struct wl_buffer *b = wl_shm_pool_create_buffer(pool, (int32_t)offsets[0], (int32_t)w, (int32_t)h, (int32_t)pitches[0], format);
    wl_shm_pool_destroy(pool);
    if (b) wl_buffer_add_listener(b, &buffer_events, v);
    return b;
}

static Import *slot_for(Video *v, uint64_t serial) {
    Import *open = NULL;
    for (unsigned i = 0; i < MAX_IMPORTS; i++) {
        Import *m = &v->imports[i];
        if (m->serial == serial && !m->stale) return m;
        if (!open && m != v->current && !m->busy) open = m;
        if (!m->serial) open = m;
    }
    if (open) {
        if (open->buffer) wl_buffer_destroy(open->buffer);
        memset(open, 0, sizeof *open);
    }
    return open;
}

static void told(Feedback *f, int64_t at, uint32_t refresh) {
    Video *v = f->video;
    for (Feedback **p = &v->waiting; *p; p = &(*p)->next) {
        if (*p == f) { *p = f->next; break; }
    }
    if (v->count == MAX_EVENTS) { v->first = (v->first + 1) % MAX_EVENTS; v->count--; }
    v->events[(v->first + v->count++) % MAX_EVENTS] = (Shown){f->tag, f->submitted, at, refresh};
    wl_proxy_destroy(f->proxy);
    free(f);
}
static void on_output(void *data, struct wl_proxy *p, struct wl_output *o) { (void)data; (void)p; (void)o; }
static void on_presented(void *data, struct wl_proxy *p, uint32_t hi, uint32_t lo, uint32_t ns,
    uint32_t refresh, uint32_t seq_hi, uint32_t seq_lo, uint32_t flags) {
    (void)p; (void)seq_hi; (void)seq_lo; (void)flags;
    Feedback *f = data;
    int64_t at = (int64_t)((uint64_t)hi << 32 | lo) * 1000000000 + ns;
    if (f->video->clock != CLOCK_MONOTONIC) at += clock_ns(CLOCK_MONOTONIC) - clock_ns(f->video->clock);
    told(f, at, refresh);
}
static void on_discarded(void *data, struct wl_proxy *p) { (void)p; told(data, 0, 0); }
static void (*const feedback_events[])(void) = {
    (void (*)(void))on_output, (void (*)(void))on_presented, (void (*)(void))on_discarded};

static void ask_when_shown(Video *v, int64_t tag, int64_t now) {
    Feedback *f = calloc(1, sizeof *f);
    if (!f) return;
    f->proxy = wl_proxy_marshal_flags(v->presentation, PRESENTATION_FEEDBACK, &wv_feedback, 1, 0, v->front, NULL);
    if (!f->proxy) { free(f); return; }
    f->video = v;
    f->tag = tag;
    f->submitted = now;
    f->next = v->waiting;
    v->waiting = f;
    listen_to(f->proxy, feedback_events, f);
}

// Shows the surface the DMA-BUF names. 0 when it is on its way, 1 when the
// compositor will not take it.
int32_t planck_wayvideo_present(uint64_t handle, uint32_t fourcc, uint64_t modifier, uint32_t w, uint32_t h,
    uint32_t planes, const int32_t *fds, size_t fd_count, const uint32_t *offsets, size_t offset_count,
    const uint32_t *pitches, size_t pitch_count, uint64_t serial, int64_t tag) {
    Video *v = (Video *)(uintptr_t)handle;
    if (!w || !h || w > 16384 || h > 16384 || !planes || planes > 4 || !serial) return 1;
    if (fd_count < planes || offset_count < planes || pitch_count < planes || lost(v)) return 1;
    Import *m = slot_for(v, serial);
    if (!m) return 1;
    if (!m->serial) {
        m->serial = serial;
        m->buffer = modifier == IN_MEMORY ? import_memory(v, fourcc, w, h, planes, fds, offsets, pitches)
            : import_planes(v, fourcc, modifier, w, h, planes, fds, offsets, pitches);
    }
    if (!m->buffer) return 1;
    bool moved = layout(v);
    if (v->picture_w != (int32_t)w || v->picture_h != (int32_t)h) {
        v->picture_w = (int32_t)w;
        v->picture_h = (int32_t)h;
        if (v->area_w > 0) fit(v);
        moved = true;
    }
    if (v->colour && !v->told && fourcc != FOURCC_XRGB) {
        v->told = true;
        SEND(v->colour, COLOUR_COEFFICIENTS, COEFFICIENTS_BT709, RANGE_LIMITED);
    }
    if (v->sdr && !v->managed && fourcc == FOURCC_P010) {
        v->managed = wl_proxy_marshal_flags(v->manager, MANAGER_SURFACE, &wv_managed, 1, 0, NULL, v->front);
        if (v->managed) SEND(v->managed, MANAGED_DESCRIBE, v->sdr, INTENT_PERCEPTUAL);
    }
    wl_surface_attach(v->front, m->buffer, 0, 0);
    wl_surface_damage_buffer(v->front, 0, 0, (int32_t)w, (int32_t)h);
    if (v->presentation && tag > 0) ask_when_shown(v, tag, clock_ns(CLOCK_MONOTONIC));
    m->busy = true;
    v->current = m;
    wl_surface_commit(v->front);
    if (moved) wl_surface_commit(v->back);
    wl_display_flush(v->display);
    return 0;
}

// Takes in what the compositor sent, without waiting. The window's own reads
// fill this queue too, but not between the pictures of one burst.
void planck_wayvideo_read(uint64_t handle) {
    Video *v = (Video *)(uintptr_t)handle;
    if (wl_display_prepare_read_queue(v->display, v->queue) == 0) {
        struct pollfd fd = {.fd = wl_display_get_fd(v->display), .events = POLLIN};
        if (poll(&fd, 1, 0) > 0) wl_display_read_events(v->display);
        else wl_display_cancel_read(v->display);
    }
    wl_display_dispatch_queue_pending(v->display, v->queue);
}

// Takes in what the compositor said and follows the window's size, which a
// held picture must do too. 1 with the next picture's fate, 0 with none.
int32_t planck_wayvideo_poll(uint64_t handle, int64_t *tag, int64_t *submitted, int64_t *presented, int64_t *refresh) {
    Video *v = (Video *)(uintptr_t)handle;
    if (!v->count) {
        planck_wayvideo_read(handle);
        if (v->current && layout(v)) {
            wl_surface_commit(v->front);
            wl_surface_commit(v->back);
            wl_display_flush(v->display);
        }
    }
    if (!v->count) return 0;
    Shown s = v->events[v->first];
    v->first = (v->first + 1) % MAX_EVENTS;
    v->count--;
    *tag = s.tag;
    *submitted = s.submitted;
    *presented = s.presented;
    *refresh = s.refresh;
    return 1;
}

// Whether the compositor may still read the picture with this serial.
int32_t planck_wayvideo_busy(uint64_t handle, uint64_t serial) {
    const Video *v = (const Video *)(uintptr_t)handle;
    for (unsigned i = 0; i < MAX_IMPORTS; i++) {
        const Import *m = &v->imports[i];
        if (m->serial == serial && !m->stale) return m->busy || m == v->current;
    }
    return 0;
}

// The decoder that made these pictures is gone. The one on screen stays.
void planck_wayvideo_forget(uint64_t handle) {
    Video *v = (Video *)(uintptr_t)handle;
    for (unsigned i = 0; i < MAX_IMPORTS; i++) {
        Import *m = &v->imports[i];
        if (!m->serial) continue;
        m->stale = true;
        if (m == v->current || m->busy) continue;
        if (m->buffer) wl_buffer_destroy(m->buffer);
        memset(m, 0, sizeof *m);
    }
}
#endif
