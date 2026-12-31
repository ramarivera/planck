// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

/*
 * Wayland registry probing, wl_output enumeration, and pixel format conversion
 * helpers for the clean-room `ext-image-copy-capture-v1` backend.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "ext_copy_internal.h"

/*
 * Weak hidden stub for the unbound foreign-toplevel handle interface referenced
 * by wayland-scanner output for `ext-image-capture-source-v1`. We only bind
 * `ext_output_image_capture_source_manager_v1`.
 */
__attribute__((visibility("hidden"), weak))
const struct wl_interface ext_foreign_toplevel_handle_v1_interface = {
    "ext_foreign_toplevel_handle_v1", 1, 0, NULL, 0, NULL,
};

uint64_t planck_ext_mono_ns(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0u;
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

void planck_ext_sleep_ns(uint64_t ns) {
    struct timespec req = {
        .tv_sec = (time_t)(ns / 1000000000ULL),
        .tv_nsec = (long)(ns % 1000000000ULL),
    };
    while (nanosleep(&req, &req) == -1 && errno == EINTR) {}
}

int planck_ext_match_output_id(const ext_wl_output_info *info, const char *want, size_t want_len) {
    char id_str[160], label_str[256];
    planck_ext_format_output_identity(info, id_str, label_str);
    if (strlen(id_str) == want_len && memcmp(id_str, want, want_len) == 0) return 1;
    if (info->name[0] && strlen(info->name) == want_len && memcmp(info->name, want, want_len) == 0) return 1;
    return 0;
}

void planck_ext_copy_str_out(const char *src, uint8_t *dst, size_t cap, size_t *len_out) {
    size_t n = strlen(src);
    if (dst && cap > 0u) {
        size_t c = n < cap ? n : cap;
        memcpy(dst, src, c);
        if (len_out) *len_out = c;
    } else if (len_out) {
        *len_out = 0u;
    }
}

int planck_ext_pump_wayland(struct wl_display *dpy, int wait_ms) {
    if (wl_display_get_error(dpy) != 0) return -1;
    while (wl_display_prepare_read(dpy) != 0) {
        if (wl_display_dispatch_pending(dpy) < 0) return -1;
    }
    while (wl_display_flush(dpy) < 0) {
        if (errno == EAGAIN) {
            struct pollfd wfd = { .fd = wl_display_get_fd(dpy), .events = POLLOUT };
            int wrc = poll(&wfd, 1, wait_ms > 0 ? wait_ms : 1);
            if (wrc <= 0) {
                wl_display_cancel_read(dpy);
                return (wrc < 0 && errno != EINTR) ? -1 : 0;
            }
            continue;
        }
        wl_display_cancel_read(dpy);
        return -1;
    }
    struct pollfd pfd = { .fd = wl_display_get_fd(dpy), .events = POLLIN };
    int prc = poll(&pfd, 1, wait_ms);
    if (prc > 0) {
        if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) {
            wl_display_cancel_read(dpy);
            return -1;
        }
        if (wl_display_read_events(dpy) < 0) return -1;
        if (wl_display_dispatch_pending(dpy) < 0) return -1;
    } else {
        wl_display_cancel_read(dpy);
        if (prc < 0 && errno != EINTR) return -1;
    }
    return wl_display_get_error(dpy) == 0 ? 0 : -1;
}

void planck_ext_write_err(uint8_t *buf, size_t cap, const char *fmt, ...) {
    if (!buf || cap == 0u) return;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf((char *)buf, cap, fmt, ap);
    va_end(ap);
    if (n < 0) buf[0] = '\0';
    else if ((size_t)n >= cap) buf[cap - 1u] = '\0';
}

void planck_ext_destroy_wl_output(struct wl_output *out) {
    if (!out) return;
    if (wl_output_get_version(out) >= WL_OUTPUT_RELEASE_SINCE_VERSION) {
        wl_output_release(out);
    } else {
        wl_output_destroy(out);
    }
}

typedef struct {
    int has_copy_mgr;
    int has_output_source_mgr;
} probe_state;

static void probe_global(
    void *data, struct wl_registry *reg, uint32_t name, const char *iface, uint32_t version
) {
    (void)reg; (void)name; (void)version;
    probe_state *p = (probe_state *)data;
    if (strcmp(iface, ext_image_copy_capture_manager_v1_interface.name) == 0) {
        p->has_copy_mgr = 1;
    } else if (strcmp(iface, ext_output_image_capture_source_manager_v1_interface.name) == 0) {
        p->has_output_source_mgr = 1;
    }
}

static void probe_global_remove(void *data, struct wl_registry *reg, uint32_t name) {
    (void)data; (void)reg; (void)name;
}

static const struct wl_registry_listener probe_reg_listener = {
    .global = probe_global,
    .global_remove = probe_global_remove,
};

int32_t planck_ext_copy_available(void) {
    struct wl_display *dpy = wl_display_connect(NULL);
    if (!dpy) return 0;
    struct wl_registry *reg = wl_display_get_registry(dpy);
    if (!reg) {
        wl_display_disconnect(dpy);
        return 0;
    }
    probe_state st = {0};
    wl_registry_add_listener(reg, &probe_reg_listener, &st);
    int rc = wl_display_roundtrip(dpy);
    wl_registry_destroy(reg);
    wl_display_disconnect(dpy);
    if (rc < 0) return 0;
    return (st.has_copy_mgr && st.has_output_source_mgr) ? 1 : 0;
}

static void out_geometry(
    void *data, struct wl_output *out, int32_t x, int32_t y,
    int32_t phys_w, int32_t phys_h, int32_t subpixel,
    const char *make, const char *model, int32_t transform
) {
    (void)out; (void)phys_w; (void)phys_h; (void)subpixel; (void)make;
    ext_wl_output_info *info = (ext_wl_output_info *)data;
    info->x = x;
    info->y = y;
    info->transform = transform;
    if (model && model[0]) {
        snprintf(info->model, sizeof(info->model), "%s", model);
    }
}

static void out_mode(
    void *data, struct wl_output *out, uint32_t flags,
    int32_t width, int32_t height, int32_t refresh_mhz
) {
    (void)out;
    ext_wl_output_info *info = (ext_wl_output_info *)data;
    if ((flags & WL_OUTPUT_MODE_CURRENT) != 0u || info->width == 0u) {
        if (width > 0 && height > 0) {
            info->width = (uint32_t)width;
            info->height = (uint32_t)height;
        }
        if (refresh_mhz > 0) {
            info->refresh_centihz = (uint32_t)((refresh_mhz + 5) / 10);
        }
    }
}

static void out_done(void *data, struct wl_output *out) { (void)data; (void)out; }
static void out_scale(void *data, struct wl_output *out, int32_t factor) { (void)data; (void)out; (void)factor; }

static void out_name(void *data, struct wl_output *out, const char *name) {
    (void)out;
    ext_wl_output_info *info = (ext_wl_output_info *)data;
    if (name && name[0]) snprintf(info->name, sizeof(info->name), "%s", name);
}

static void out_description(void *data, struct wl_output *out, const char *desc) {
    (void)out;
    ext_wl_output_info *info = (ext_wl_output_info *)data;
    if (desc && desc[0]) snprintf(info->desc, sizeof(info->desc), "%s", desc);
}

static const struct wl_output_listener output_listener = {
    .geometry = out_geometry,
    .mode = out_mode,
    .done = out_done,
    .scale = out_scale,
    .name = out_name,
    .description = out_description,
};

void planck_ext_format_output_identity(
    const ext_wl_output_info *info, char id_out[160], char label_out[256]
) {
    char short_name[128];
    if (info->name[0]) {
        snprintf(short_name, sizeof(short_name), "%s", info->name);
    } else if (info->model[0]) {
        snprintf(short_name, sizeof(short_name), "%s", info->model);
    } else {
        snprintf(short_name, sizeof(short_name), "output-%u", info->global_name);
    }
    snprintf(id_out, 160u, "wayland:%s", short_name);
    if (info->desc[0]) {
        snprintf(label_out, 256u, "%s", info->desc);
    } else {
        snprintf(label_out, 256u, "%s", short_name);
    }
}

size_t planck_ext_pick_primary_output(const ext_wl_output_info *outs, size_t count) {
    for (size_t i = 0u; i < count; i++) {
        if (outs[i].x == 0 && outs[i].y == 0) return i;
    }
    return 0u;
}

static void enum_global(
    void *data, struct wl_registry *reg, uint32_t name, const char *iface, uint32_t version
) {
    ext_enum_state *e = (ext_enum_state *)data;
    if (strcmp(iface, wl_output_interface.name) == 0 && e->output_count < MAX_WL_OUTPUTS) {
        uint32_t v = version < 4u ? version : 4u;
        ext_wl_output_info *info = &e->outputs[e->output_count];
        memset(info, 0, sizeof(*info));
        info->global_name = name;
        info->proxy = (struct wl_output *)wl_registry_bind(reg, name, &wl_output_interface, v);
        if (info->proxy) {
            wl_output_add_listener(info->proxy, &output_listener, info);
            e->output_count++;
        }
    } else if (strcmp(iface, ext_image_copy_capture_manager_v1_interface.name) == 0) {
        e->has_copy_mgr = 1;
        if (e->bind_managers && !e->copy_mgr) {
            e->copy_mgr = (struct ext_image_copy_capture_manager_v1 *)wl_registry_bind(
                reg, name, &ext_image_copy_capture_manager_v1_interface, 1u
            );
        }
    } else if (strcmp(iface, ext_output_image_capture_source_manager_v1_interface.name) == 0) {
        e->has_source_mgr = 1;
        if (e->bind_managers && !e->source_mgr) {
            e->source_mgr = (struct ext_output_image_capture_source_manager_v1 *)wl_registry_bind(
                reg, name, &ext_output_image_capture_source_manager_v1_interface, 1u
            );
        }
    } else if (e->bind_managers && strcmp(iface, wl_shm_interface.name) == 0 && !e->shm) {
        e->shm = (struct wl_shm *)wl_registry_bind(reg, name, &wl_shm_interface, 1u);
    }
}

static void enum_global_remove(void *data, struct wl_registry *reg, uint32_t name) {
    (void)data; (void)reg; (void)name;
}

const struct wl_registry_listener planck_ext_enum_reg_listener = {
    .global = enum_global,
    .global_remove = enum_global_remove,
};

static void put_u32_le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8u) & 0xffu);
    p[2] = (uint8_t)((v >> 16u) & 0xffu);
    p[3] = (uint8_t)((v >> 24u) & 0xffu);
}

static void put_u16_le(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8u) & 0xffu);
}

int32_t planck_ext_copy_list_displays(
    uint8_t *out, size_t out_cap, size_t *needed_out, uint8_t *err_out, size_t err_cap
) {
    if (needed_out) *needed_out = 0u;
    struct wl_display *dpy = wl_display_connect(NULL);
    if (!dpy) {
        planck_ext_write_err(err_out, err_cap, "ext-copy: cannot connect to Wayland display");
        return PLANCK_SHIM_ERR_NO_DISP;
    }
    struct wl_registry *reg = wl_display_get_registry(dpy);
    if (!reg) {
        wl_display_disconnect(dpy);
        planck_ext_write_err(err_out, err_cap, "ext-copy: failed to get Wayland registry");
        return PLANCK_SHIM_ERR_BACKEND;
    }
    ext_enum_state st;
    memset(&st, 0, sizeof(st));
    wl_registry_add_listener(reg, &planck_ext_enum_reg_listener, &st);
    int rc1 = wl_display_roundtrip(dpy);
    int rc2 = (rc1 >= 0) ? wl_display_roundtrip(dpy) : -1;

    int32_t ret = PLANCK_SHIM_OK;
    if (rc1 < 0 || rc2 < 0) {
        planck_ext_write_err(err_out, err_cap, "ext-copy: Wayland display roundtrip failed");
        ret = PLANCK_SHIM_ERR_BACKEND;
    } else if (!st.has_copy_mgr || !st.has_source_mgr) {
        planck_ext_write_err(err_out, err_cap, "ext-copy: compositor does not advertise ext-image-copy-capture-v1");
        ret = PLANCK_SHIM_ERR_NO_EXT;
    } else if (st.output_count == 0u) {
        planck_ext_write_err(err_out, err_cap, "ext-copy: compositor reported no Wayland outputs");
        ret = PLANCK_SHIM_ERR_NO_DISP;
    } else {
        size_t primary_idx = planck_ext_pick_primary_output(st.outputs, st.output_count);
        size_t total = 0u;
        for (size_t i = 0u; i < st.output_count; i++) {
            char id_str[160], label_str[256];
            planck_ext_format_output_identity(&st.outputs[i], id_str, label_str);
            total += 25u + strlen(id_str) + strlen(label_str);
        }
        if (needed_out) *needed_out = total;
        if (!out || out_cap < total) {
            ret = PLANCK_SHIM_ERR_SMALL_BUF;
        } else {
            size_t pos = 0u;
            for (size_t i = 0u; i < st.output_count; i++) {
                const ext_wl_output_info *info = &st.outputs[i];
                char id_str[160], label_str[256];
                planck_ext_format_output_identity(info, id_str, label_str);
                uint16_t id_len = (uint16_t)strlen(id_str);
                uint16_t nm_len = (uint16_t)strlen(label_str);
                uint32_t w = info->width;
                uint32_t h = info->height;
                if (info->transform == WL_OUTPUT_TRANSFORM_90 || info->transform == WL_OUTPUT_TRANSFORM_270
                    || info->transform == WL_OUTPUT_TRANSFORM_FLIPPED_90
                    || info->transform == WL_OUTPUT_TRANSFORM_FLIPPED_270) {
                    uint32_t tmp = w; w = h; h = tmp;
                }
                uint8_t *p = out + pos;
                put_u32_le(p + 0u, (uint32_t)info->x);
                put_u32_le(p + 4u, (uint32_t)info->y);
                put_u32_le(p + 8u, w);
                put_u32_le(p + 12u, h);
                put_u32_le(p + 16u, info->refresh_centihz);
                p[20] = (i == primary_idx) ? 1u : 0u;
                put_u16_le(p + 21u, id_len);
                put_u16_le(p + 23u, nm_len);
                memcpy(p + 25u, id_str, id_len);
                memcpy(p + 25u + id_len, label_str, nm_len);
                pos += 25u + id_len + nm_len;
            }
        }
    }

    for (size_t i = 0u; i < st.output_count; i++) planck_ext_destroy_wl_output(st.outputs[i].proxy);
    wl_registry_destroy(reg);
    wl_display_disconnect(dpy);
    return ret;
}

static int has_shm_fmt(const uint32_t *fmts, size_t n, uint32_t want) {
    for (size_t i = 0u; i < n; i++) {
        if (fmts[i] == want) return 1;
    }
    return 0;
}

int planck_ext_pick_shm_format(
    const uint32_t *fmts, size_t n, uint32_t *shm_out, uint32_t *drm_out, int *conv_out
) {
    static const struct { uint32_t shm; uint32_t drm; int conv; } table[] = {
        { WL_SHM_FORMAT_XRGB8888,     FOURCC_XRGB8888, EXT_CONV_NONE },
        { WL_SHM_FORMAT_ARGB8888,     FOURCC_ARGB8888, EXT_CONV_NONE },
        { WL_SHM_FORMAT_XBGR8888,     FOURCC_XBGR8888, EXT_CONV_NONE },
        { WL_SHM_FORMAT_ABGR8888,     FOURCC_ABGR8888, EXT_CONV_NONE },
        { WL_SHM_FORMAT_BGRX8888,     FOURCC_XRGB8888, EXT_CONV_BGRA_BE_TO_XRGB },
        { WL_SHM_FORMAT_BGRA8888,     FOURCC_XRGB8888, EXT_CONV_BGRA_BE_TO_XRGB },
        { WL_SHM_FORMAT_RGBX8888,     FOURCC_XRGB8888, EXT_CONV_RGBA_BE_TO_XRGB },
        { WL_SHM_FORMAT_RGBA8888,     FOURCC_XRGB8888, EXT_CONV_RGBA_BE_TO_XRGB },
        { WL_SHM_FORMAT_XRGB2101010,  FOURCC_XRGB8888, EXT_CONV_XRGB2101010_TO_XRGB },
        { WL_SHM_FORMAT_ARGB2101010,  FOURCC_XRGB8888, EXT_CONV_XRGB2101010_TO_XRGB },
        { WL_SHM_FORMAT_XBGR2101010,  FOURCC_XRGB8888, EXT_CONV_XBGR2101010_TO_XRGB },
        { WL_SHM_FORMAT_ABGR2101010,  FOURCC_XRGB8888, EXT_CONV_XBGR2101010_TO_XRGB },
    };
    for (size_t i = 0u; i < sizeof(table) / sizeof(table[0]); i++) {
        if (has_shm_fmt(fmts, n, table[i].shm)) {
            *shm_out = table[i].shm;
            *drm_out = table[i].drm;
            *conv_out = table[i].conv;
            return 1;
        }
    }
    return 0;
}

uint32_t planck_ext_convert_pixel(const uint8_t *sp, int conv) {
    uint32_t v;
    memcpy(&v, sp, 4u);
    switch (conv) {
        case EXT_CONV_NONE:
            return v;
        case EXT_CONV_BGRA_BE_TO_XRGB:
            return (uint32_t)sp[3] | ((uint32_t)sp[2] << 8u) | ((uint32_t)sp[1] << 16u) | 0xff000000u;
        case EXT_CONV_RGBA_BE_TO_XRGB:
            return (uint32_t)sp[1] | ((uint32_t)sp[2] << 8u) | ((uint32_t)sp[3] << 16u) | 0xff000000u;
        case EXT_CONV_XRGB2101010_TO_XRGB: {
            uint32_t r = (v >> 22u) & 0xffu;
            uint32_t g = (v >> 12u) & 0xffu;
            uint32_t b = (v >> 2u) & 0xffu;
            return b | (g << 8u) | (r << 16u) | 0xff000000u;
        }
        case EXT_CONV_XBGR2101010_TO_XRGB: {
            uint32_t b = (v >> 22u) & 0xffu;
            uint32_t g = (v >> 12u) & 0xffu;
            uint32_t r = (v >> 2u) & 0xffu;
            return b | (g << 8u) | (r << 16u) | 0xff000000u;
        }
        default:
            return v;
    }
}
