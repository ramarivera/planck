// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

// Shared by the two halves of the VA-API decoder: vaapi_dec_shim.c decodes,
// vaapi_dec_out.c hands the pictures on.
#ifndef PLANCK_VAAPI_DEC_STATE_H
#define PLANCK_VAAPI_DEC_STATE_H
#define _POSIX_C_SOURCE 200809L

#include <drm_fourcc.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <va/va.h>
#include <va/va_dec_hevc.h>
#include <va/va_drm.h>
#include <va/va_drmcommon.h>
#include <va/va_vpp.h>

enum {
    DEC_PROFILE_HEVC_MAIN = 1,
    DEC_PROFILE_HEVC_MAIN10 = 2,
    DEC_PROFILE_H264_CONSTRAINED_BASELINE = 3,
    DEC_PROFILE_H264_MAIN = 4,
    DEC_PROFILE_H264_HIGH = 5,
};

enum {
    DEC_PROBE_HEVC_MAIN = 1u << 0,
    DEC_PROBE_HEVC_MAIN10 = 1u << 1,
    DEC_PROBE_H264 = 1u << 2,
};

#define MAX_DEC_SURFACES 32
#define MAX_DEC_VA_BUFS 512
#define MAX_RGB_SURFACES 8

typedef struct {
    VASurfaceID id;
    bool exported;
    uint32_t drm_fourcc;
    uint64_t modifier;
    uint32_t planes;
    int32_t fds[4];
    uint32_t offsets[4];
    uint32_t pitches[4];
    uint64_t serial;
} SurfaceSlot;

typedef struct {
    int fd;
    VADisplay dpy;
    char vendor[256];

    VAConfigID config;
    VAContextID ctx;
    bool has_config;
    bool has_ctx;
    uint32_t active_profile;
    uint32_t coded_w;
    uint32_t coded_h;
    uint32_t ten_bit;
    uint32_t num_surfaces;
    SurfaceSlot surfaces[MAX_DEC_SURFACES];

    // Fallback staging VAImage for YUV readback when vaDeriveImage fails.
    VAImage yuv_img;
    bool has_yuv_img;

    // Lazy VPP + BGRA surface for readback_bgra().
    VAConfigID vpp_config;
    VAContextID vpp_ctx;
    VASurfaceID bgra_surf;
    uint32_t bgra_w;
    uint32_t bgra_h;
    bool has_vpp;
    VAImage bgra_img;
    bool has_bgra_img;

    // Pictures converted for a compositor that reads no YUV (convert_rgb).
    VAConfigID rgb_config;
    VAContextID rgb_ctx;
    uint32_t rgb_w;
    uint32_t rgb_h;
    bool has_rgb;
    SurfaceSlot rgb[MAX_RGB_SURFACES];
} VaDecState;

static inline void set_err(uint8_t *buf, size_t cap, const char *fmt, ...) {
    if (!buf || cap == 0) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf((char *)buf, cap, fmt, ap);
    va_end(ap);
    if (n < 0) {
        buf[0] = '\0';
    }
}

static inline void set_va_err(uint8_t *buf, size_t cap, const char *what, VAStatus st) {
    const char *s = vaErrorStr(st);
    set_err(buf, cap, "vaapi-dec: %s: %s (%d)", what, s ? s : "unknown", (int)st);
}

static inline int copy_path(const uint8_t *path, size_t len, char *out, size_t cap) {
    if (!path || len == 0 || len >= cap) {
        return -1;
    }
    for (size_t i = 0; i < len; i++) {
        if (path[i] == 0) {
            return -1;
        }
    }
    memcpy(out, path, len);
    out[len] = '\0';
    return 0;
}

static inline size_t copy_cstr(const char *src, uint8_t *dst, size_t cap) {
    if (!src || !dst || cap == 0) {
        return 0;
    }
    size_t n = strlen(src);
    if (n > cap) {
        n = cap;
    }
    memcpy(dst, src, n);
    return n;
}

static inline bool has_vld(VADisplay dpy, VAProfile profile) {
    int max_ep = vaMaxNumEntrypoints(dpy);
    if (max_ep <= 0 || max_ep > 64) {
        return false;
    }
    VAEntrypoint eps[64];
    int got = 0;
    if (vaQueryConfigEntrypoints(dpy, profile, eps, &got) != VA_STATUS_SUCCESS) {
        return false;
    }
    for (int i = 0; i < got; i++) {
        if (eps[i] == VAEntrypointVLD) {
            return true;
        }
    }
    return false;
}

void va_close_slot_fds(SurfaceSlot *sl);
// Frees every surface made for reading pictures back or converting them.
void va_destroy_outputs(VaDecState *st);
#endif
