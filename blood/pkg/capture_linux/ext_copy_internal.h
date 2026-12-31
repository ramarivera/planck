// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

/* Internal declarations shared between ext_copy_outputs.c and ext_copy_shim.c. */

#ifndef PLANCK_EXT_COPY_INTERNAL_H
#define PLANCK_EXT_COPY_INTERNAL_H

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <wayland-client.h>

#include "ext-image-capture-source-v1-client-protocol.h"
#include "ext-image-copy-capture-v1-client-protocol.h"

#define PLANCK_SHIM_OK             0
#define PLANCK_SHIM_ERR_INVALID   -1
#define PLANCK_SHIM_ERR_NOMEM     -2
#define PLANCK_SHIM_ERR_NO_DISP   -3
#define PLANCK_SHIM_ERR_NO_EXT    -4
#define PLANCK_SHIM_ERR_TIMEOUT   -5
#define PLANCK_SHIM_ERR_LOST      -6
#define PLANCK_SHIM_ERR_SMALL_BUF -7
#define PLANCK_SHIM_ERR_DECLINED  -9
#define PLANCK_SHIM_ERR_CLOSED    -10
#define PLANCK_SHIM_ERR_UNSUP     -11
#define PLANCK_SHIM_ERR_BACKEND   -12

#define FOURCC_XRGB8888 0x34325258u
#define FOURCC_ARGB8888 0x34325241u
#define FOURCC_XBGR8888 0x34324258u
#define FOURCC_ABGR8888 0x34324241u

#define MAX_WL_OUTPUTS   32u
#define MAX_SHM_FORMATS  64u
#define MAX_DAMAGE_RECTS 64u
#define OPEN_TIMEOUT_MS  5000u

enum {
    EXT_CONV_NONE = 0,
    EXT_CONV_BGRA_BE_TO_XRGB = 1,
    EXT_CONV_RGBA_BE_TO_XRGB = 2,
    EXT_CONV_XRGB2101010_TO_XRGB = 3,
    EXT_CONV_XBGR2101010_TO_XRGB = 4,
};

typedef struct {
    struct wl_output *proxy;
    uint32_t global_name;
    int32_t x;
    int32_t y;
    uint32_t width;
    uint32_t height;
    uint32_t refresh_centihz;
    int32_t transform;
    char name[128];
    char desc[256];
    char model[128];
} ext_wl_output_info;

typedef struct {
    struct wl_shm *shm;
    struct ext_image_copy_capture_manager_v1 *copy_mgr;
    struct ext_output_image_capture_source_manager_v1 *source_mgr;
    ext_wl_output_info outputs[MAX_WL_OUTPUTS];
    size_t output_count;
    int bind_managers;
    int has_copy_mgr;
    int has_source_mgr;
} ext_enum_state;

extern const struct wl_registry_listener planck_ext_enum_reg_listener;

uint64_t planck_ext_mono_ns(void);
void planck_ext_sleep_ns(uint64_t ns);
void planck_ext_write_err(uint8_t *buf, size_t cap, const char *fmt, ...);
void planck_ext_destroy_wl_output(struct wl_output *out);
void planck_ext_format_output_identity(
    const ext_wl_output_info *info, char id_out[160], char label_out[256]
);
int planck_ext_match_output_id(const ext_wl_output_info *info, const char *want, size_t want_len);
void planck_ext_copy_str_out(const char *src, uint8_t *dst, size_t cap, size_t *len_out);
int planck_ext_pump_wayland(struct wl_display *dpy, int wait_ms);
size_t planck_ext_pick_primary_output(const ext_wl_output_info *outs, size_t count);
int planck_ext_pick_shm_format(
    const uint32_t *fmts, size_t n, uint32_t *shm_out, uint32_t *drm_out, int *conv_out
);
uint32_t planck_ext_convert_pixel(const uint8_t *sp, int conv);

#endif
