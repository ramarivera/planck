// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// Included in the Linux shell. GUI thread only.
#pragma once
#include <errno.h>
#include <linux/memfd.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <wayland-client.h>
#include <wayland-cursor.h>

// The staged shell uses _POSIX_C_SOURCE, which hides this GNU prototype.
extern int memfd_create(const char *, unsigned int);

typedef struct {
    LinuxShell *owner;
    struct wl_surface *surface;
    struct wl_buffer *buffer;
    uint64_t revision;
    int32_t scale, x, y;
    struct wl_pointer *pointer;
    uint32_t serial;
    int32_t mode;
    uint32_t kind;
} PlanckWlCursor;

static PlanckWlCursor planck_wc;

static int32_t planck_wc_scale(LinuxShell *s) {
    if (!s || s->wl_comp_ver < 3 || s->wl_buffer_scale < 1 ||
        s->wl_buffer_scale > 512) return 1;
    return s->wl_buffer_scale;
}

static uint32_t planck_wayland_dpi(LinuxShell *s) {
    return 96u * planck_wc_scale(s);
}

// Older compositors lack cursor-shape-v1. Keep a themed local arrow
// alive for the lifetime of the shell so leaving the stream still works.
static struct wl_cursor_image *planck_local_arrow(LinuxShell *s) {
    if (!s->planck_shm || !s->wl_comp) return NULL;
    if (!s->planck_theme) s->planck_theme = wl_cursor_theme_load(NULL, 24, s->planck_shm);
    if (!s->planck_theme) return NULL;
    struct wl_cursor *arrow = wl_cursor_theme_get_cursor(s->planck_theme, "default");
    if (!arrow) arrow = wl_cursor_theme_get_cursor(s->planck_theme, "left_ptr");
    if (!arrow || !arrow->image_count) return NULL;
    if (!s->planck_arrow) s->planck_arrow = wl_compositor_create_surface(s->wl_comp);
    return s->planck_arrow ? arrow->images[0] : NULL;
}

static void planck_local_cursor(LinuxShell *s) {
    if (!s->ptr_inside || !s->wl_ptr) return;
    if (s->cur_mgr && wayland_set_cursor(s, s->cur_kind)) return;
    struct wl_cursor_image *im = planck_local_arrow(s);
    if (!im) return;
    struct wl_buffer *buffer = wl_cursor_image_get_buffer(im);
    if (!buffer) return;
    wl_pointer_set_cursor(s->wl_ptr, s->ptr_serial, s->planck_arrow, im->hotspot_x, im->hotspot_y);
    wl_surface_attach(s->planck_arrow, buffer, 0, 0);
    wl_surface_damage(s->planck_arrow, 0, 0, INT32_MAX, INT32_MAX);
    wl_surface_commit(s->planck_arrow);
}

static uint32_t planck_wc_pad(uint32_t n, uint32_t scale) {
    return (n + scale - 1) / scale * scale;
}

// Fresh immutable storage per revision. Transparent right/bottom padding
// keeps the buffer a whole number of surface units at integer scales.
static struct wl_buffer *planck_wc_bitmap(struct wl_shm *shm, uint32_t scale,
                                          uint32_t w, uint32_t h, const uint8_t *src) {
    uint32_t bw = planck_wc_pad(w, scale), bh = planck_wc_pad(h, scale);
    int32_t stride = 4 * bw, size = stride * bh;
    int fd = memfd_create("planck-cursor", MFD_CLOEXEC);
    if (fd < 0) return NULL;
    struct wl_buffer *buffer = NULL;
    if (ftruncate(fd, size) != 0) goto done;
    uint32_t rows = bw == w ? 1 : h;
    for (uint32_t row = 0; row < rows; ++row) {
        size_t left = bw == w ? 4 * w * h : 4 * w;
        off_t offset = row * stride;
        while (left) {
            ssize_t n = pwrite(fd, src, left, offset);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) goto done;
            src += n;
            offset += n;
            left -= n;
        }
    }
    struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, size);
    if (pool) {
        buffer = wl_shm_pool_create_buffer(pool, 0, bw, bh, stride, WL_SHM_FORMAT_ARGB8888);
        wl_shm_pool_destroy(pool);
    }
done:
    close(fd);
    return buffer;
}

static void planck_wc_reset(LinuxShell *s) {
    PlanckWlCursor *c = &planck_wc;
    if (!c->owner) return;
    // Keyboard focus can be lost while pointer focus remains.
    if (c->mode && s && s == c->owner) planck_local_cursor(s);
    if (c->surface) wl_surface_destroy(c->surface);
    if (c->buffer) wl_buffer_destroy(c->buffer);
    memset(c, 0, sizeof(*c));
}

static int planck_wc_current(const PlanckWlCursor *c, LinuxShell *s, int32_t mode) {
    return c->mode == mode && c->pointer == s->wl_ptr &&
           c->serial == s->ptr_serial && c->kind == s->cur_kind;
}

static int32_t planck_wayland_cursor(LinuxShell *s, int32_t mode, uint64_t revision,
                                     uint32_t width, uint32_t height,
                                     uint32_t hot_x, uint32_t hot_y,
                                     const uint8_t *bgra, uint64_t count) {
    PlanckWlCursor *c = &planck_wc;
    if (c->owner && c->owner != s) return 0;
    if (!mode) {
        planck_wc_reset(s);
        return 1;
    }
    // Never override a local cursor we cannot restore.
    if (!s || !s->wl_dpy || !s->wl_ptr || !s->ptr_inside || !s->focused ||
        (mode != 1 && mode != 2)) goto fail;
    if (!s->cur_mgr && !c->owner) {
        struct wl_cursor_image *arrow = planck_local_arrow(s);
        if (!arrow || !wl_cursor_image_get_buffer(arrow)) goto fail;
    }

    int32_t scale = planck_wc_scale(s);
    if (mode == 2 && (!c->buffer || c->revision != revision || c->scale != scale)) {
        if (!s->wl_comp || !width || width > 512 || !height || height > 512 ||
            hot_x >= width || hot_y >= height ||
            !bgra || count != 4u * width * height) goto fail;
        c->owner = s;
        if (!s->planck_shm) goto fail;
        if (!c->surface) c->surface = wl_compositor_create_surface(s->wl_comp);
        if (!c->surface) goto fail;
        struct wl_buffer *next = planck_wc_bitmap(s->planck_shm, scale, width, height, bgra);
        if (!next) goto fail;
        if (c->buffer) wl_buffer_destroy(c->buffer);
        c->buffer = next;
        c->revision = revision;
        c->scale = scale;
        c->x = hot_x / scale;
        c->y = hot_y / scale;
    } else if (planck_wc_current(c, s, mode)) {
        return 1;
    }

    if (mode == 1) {
        wl_pointer_set_cursor(s->wl_ptr, s->ptr_serial, NULL, 0, 0);
    } else {
        // Losing pointer focus can unmap the cursor surface. Reattach
        // even on a cache hit when the pointer or enter serial changed.
        wl_pointer_set_cursor(s->wl_ptr, s->ptr_serial, c->surface, c->x, c->y);
        if (s->wl_comp_ver >= 3) wl_surface_set_buffer_scale(c->surface, scale);
        wl_surface_attach(c->surface, c->buffer, 0, 0);
        wl_surface_damage(c->surface, 0, 0, INT32_MAX, INT32_MAX);
        wl_surface_commit(c->surface);
    }
    c->owner = s;
    c->mode = mode;
    c->pointer = s->wl_ptr;
    c->serial = s->ptr_serial;
    c->kind = s->cur_kind;
    if (wl_display_flush(s->wl_dpy) < 0 && errno != EAGAIN) goto fail;
    return 1;

fail:
    planck_wc_reset(s);
    return 0;
}

static void planck_cursor_shutdown(LinuxShell *s) {
    if (planck_wc.owner == s) planck_wc_reset(NULL);
    if (s->planck_arrow) wl_surface_destroy(s->planck_arrow);
    if (s->planck_theme) wl_cursor_theme_destroy(s->planck_theme);
    if (s->planck_shm) wl_shm_destroy(s->planck_shm);
    s->planck_arrow = NULL;
    s->planck_theme = NULL;
    s->planck_shm = NULL;
}
