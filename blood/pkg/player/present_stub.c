// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

// Portable non-Linux stub for `planck.player` Linux EGL/GLES2+GBM presenter.
// Keeps monotonic clock, nanosleep, and DmaBuf C struct layout checks functional
// across macOS and Windows.

#if defined(_WIN32)
#include <windows.h>
#else
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <time.h>
#endif

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define PLANCK_PRESENT_OK          0
#define PLANCK_PRESENT_ERR_INVALID -1
#define PLANCK_PRESENT_ERR_UNSUP   -3

#define PLANCK_FOURCC_NV12     0x3231564EU
#define PLANCK_FOURCC_P010     0x30313050U
#define PLANCK_FOURCC_XRGB8888 0x34325258U
#define PLANCK_FOURCC_ARGB8888 0x34325241U
#define PLANCK_FOURCC_XBGR8888 0x34324258U
#define PLANCK_FOURCC_ABGR8888 0x34324241U

typedef struct {
    uint32_t fourcc;
    uint32_t _pad0;
    uint64_t modifier;
    uint32_t width;
    uint32_t height;
    uint32_t planes;
    int32_t  fds[4];
    uint32_t offsets[4];
    uint32_t pitches[4];
    uint64_t cpu_ptr;
    uint8_t  memory;
    uint8_t  _pad1[7];
    uint64_t serial;
} planck_dmabuf_c_layout;

static void present_set_err(uint8_t *buf, size_t cap, const char *msg) {
    if (!buf || cap == 0) return;
    size_t n = strlen(msg);
    if (n >= cap) n = cap - 1u;
    memcpy(buf, msg, n);
    buf[n] = 0;
}

uint64_t planck_present_mono_ns(void) {
#if defined(_WIN32)
    LARGE_INTEGER freq, ctr;
    if (!QueryPerformanceFrequency(&freq) || freq.QuadPart == 0 || !QueryPerformanceCounter(&ctr)) {
        return 0u;
    }
    // Whole seconds first: the counter times a billion overflows after 15 minutes of uptime.
    return (uint64_t)(ctr.QuadPart / freq.QuadPart * 1000000000LL + ctr.QuadPart % freq.QuadPart * 1000000000LL / freq.QuadPart);
#else
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0u;
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
#endif
}

void planck_present_sleep_ns(uint64_t ns) {
    if (ns == 0u) return;
#if defined(_WIN32)
    DWORD ms = (DWORD)((ns + 999999ULL) / 1000000ULL);
    Sleep(ms);
#else
    struct timespec req;
    req.tv_sec = (time_t)(ns / 1000000000ULL);
    req.tv_nsec = (long)(ns % 1000000000ULL);
    while (nanosleep(&req, &req) == -1 && errno == EINTR) {}
#endif
}

int32_t planck_present_dmabuf_abi_info(
    uint32_t *fourccs_out, size_t fourccs_len,
    uint64_t *layout_out, size_t layout_len
) {
    if (!fourccs_out || fourccs_len < 6u || !layout_out || layout_len < 12u) {
        return PLANCK_PRESENT_ERR_INVALID;
    }
    fourccs_out[0] = PLANCK_FOURCC_NV12;
    fourccs_out[1] = PLANCK_FOURCC_P010;
    fourccs_out[2] = PLANCK_FOURCC_XRGB8888;
    fourccs_out[3] = PLANCK_FOURCC_ARGB8888;
    fourccs_out[4] = PLANCK_FOURCC_XBGR8888;
    fourccs_out[5] = PLANCK_FOURCC_ABGR8888;

    layout_out[0]  = (uint64_t)sizeof(planck_dmabuf_c_layout);
    layout_out[1]  = (uint64_t)offsetof(planck_dmabuf_c_layout, fourcc);
    layout_out[2]  = (uint64_t)offsetof(planck_dmabuf_c_layout, modifier);
    layout_out[3]  = (uint64_t)offsetof(planck_dmabuf_c_layout, width);
    layout_out[4]  = (uint64_t)offsetof(planck_dmabuf_c_layout, height);
    layout_out[5]  = (uint64_t)offsetof(planck_dmabuf_c_layout, planes);
    layout_out[6]  = (uint64_t)offsetof(planck_dmabuf_c_layout, fds);
    layout_out[7]  = (uint64_t)offsetof(planck_dmabuf_c_layout, offsets);
    layout_out[8]  = (uint64_t)offsetof(planck_dmabuf_c_layout, pitches);
    layout_out[9]  = (uint64_t)offsetof(planck_dmabuf_c_layout, cpu_ptr);
    layout_out[10] = (uint64_t)offsetof(planck_dmabuf_c_layout, memory);
    layout_out[11] = (uint64_t)offsetof(planck_dmabuf_c_layout, serial);
    return PLANCK_PRESENT_OK;
}

uint8_t *planck_present_open(
    const uint8_t *render_node, size_t render_node_len,
    uint32_t width, uint32_t height, double scale,
    uint32_t *caps_out, uint8_t *err_out, size_t err_cap
) {
    (void)render_node; (void)render_node_len; (void)width; (void)height; (void)scale;
    if (caps_out) *caps_out = 0u;
    present_set_err(err_out, err_cap, "Linux GBM/EGL presenter is unavailable on this platform");
    return NULL;
}

int32_t planck_present_resize(uint8_t *raw, uint32_t width, uint32_t height, uint8_t *err_out, size_t err_cap) {
    (void)raw; (void)width; (void)height;
    present_set_err(err_out, err_cap, "Linux GBM/EGL presenter is unavailable on this platform");
    return PLANCK_PRESENT_ERR_UNSUP;
}

int32_t planck_present_set_overlay_atlas(
    uint8_t *raw, const uint8_t *pix, size_t pix_len, uint32_t w, uint32_t h,
    uint8_t *err_out, size_t err_cap
) {
    (void)raw; (void)pix; (void)pix_len; (void)w; (void)h;
    present_set_err(err_out, err_cap, "Linux GBM/EGL presenter is unavailable on this platform");
    return PLANCK_PRESENT_ERR_UNSUP;
}

int32_t planck_present_set_overlay(uint8_t *raw, const float *packed_rects, size_t float_len, uint32_t count) {
    (void)raw; (void)packed_rects; (void)float_len; (void)count;
    return PLANCK_PRESENT_ERR_UNSUP;
}

int32_t planck_present_bgra(
    uint8_t *raw, const uint8_t *pixels, size_t pixels_len,
    uint32_t width, uint32_t height, uint32_t stride, int64_t pts,
    uint64_t *presented_ns, uint8_t *err_out, size_t err_cap
) {
    (void)raw; (void)pixels; (void)pixels_len; (void)width; (void)height; (void)stride; (void)pts;
    if (presented_ns) *presented_ns = 0u;
    present_set_err(err_out, err_cap, "Linux GBM/EGL presenter is unavailable on this platform");
    return PLANCK_PRESENT_ERR_UNSUP;
}

int32_t planck_present_dmabuf(
    uint8_t *raw, uint32_t fourcc, uint64_t modifier,
    uint32_t width, uint32_t height, uint32_t planes,
    const int32_t *fds, size_t fds_len,
    const uint32_t *offsets, size_t offsets_len,
    const uint32_t *pitches, size_t pitches_len,
    int64_t pts, uint64_t *presented_ns, uint8_t *err_out, size_t err_cap
) {
    (void)raw; (void)fourcc; (void)modifier; (void)width; (void)height; (void)planes;
    (void)fds; (void)fds_len; (void)offsets; (void)offsets_len; (void)pitches; (void)pitches_len;
    (void)pts;
    if (presented_ns) *presented_ns = 0u;
    present_set_err(err_out, err_cap, "Linux GBM/EGL presenter is unavailable on this platform");
    return PLANCK_PRESENT_ERR_UNSUP;
}

int32_t planck_present_test_gbm_dmabuf(
    uint8_t *raw, uint32_t width, uint32_t height,
    uint8_t r, uint8_t g, uint8_t b, int64_t pts,
    uint64_t *presented_ns, uint8_t *err_out, size_t err_cap
) {
    (void)raw; (void)width; (void)height; (void)r; (void)g; (void)b; (void)pts;
    if (presented_ns) *presented_ns = 0u;
    present_set_err(err_out, err_cap, "Linux GBM/EGL presenter is unavailable on this platform");
    return PLANCK_PRESENT_ERR_UNSUP;
}

int32_t planck_present_read_pixel(
    uint8_t *raw, uint32_t x, uint32_t y,
    uint8_t *rgba_out, size_t rgba_len,
    uint8_t *err_out, size_t err_cap
) {
    (void)raw; (void)x; (void)y; (void)rgba_out; (void)rgba_len;
    present_set_err(err_out, err_cap, "Linux GBM/EGL presenter is unavailable on this platform");
    return PLANCK_PRESENT_ERR_UNSUP;
}

void planck_present_close(uint8_t *raw) { (void)raw; }
