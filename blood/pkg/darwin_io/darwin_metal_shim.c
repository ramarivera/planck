/* Copyright 2026 Planck Contributors. Licensed under Apache-2.0. */
/* Portable non-Apple C11 stubs for `darwin_metal_shim` (CAMetalLayer, PyroWave Metal, GPU enum). */

#include "darwin_io_shim.h"
#include <string.h>

static void set_unsup(uint8_t *err_ptr, size_t err_len, const char *op) {
    if (!err_ptr || err_len == 0) return;
    const char *prefix = "macOS Metal/QuartzCore/IOSurface unavailable on this platform: ";
    size_t plen = strlen(prefix);
    size_t olen = op ? strlen(op) : 0;
    size_t pos = 0;
    for (size_t i = 0; i < plen && pos + 1 < err_len; i++) err_ptr[pos++] = (uint8_t)prefix[i];
    for (size_t i = 0; i < olen && pos + 1 < err_len; i++) err_ptr[pos++] = (uint8_t)op[i];
    err_ptr[pos] = 0;
}

int32_t planck_darwin_mach_now_ns(int64_t *ns_out) {
    if (ns_out) *ns_out = 0;
    return PLANCK_DARWIN_ERR_UNSUPPORTED;
}

int32_t planck_darwin_metal_list_gpus(
    planck_darwin_gpu_info_t *out_ptr, size_t out_len, size_t *count_out,
    uint8_t *err_ptr, size_t err_len) {
    (void)out_ptr; (void)out_len;
    if (count_out) *count_out = 0;
    set_unsup(err_ptr, err_len, "metal_list_gpus");
    return PLANCK_DARWIN_ERR_UNSUPPORTED;
}

void *planck_darwin_present_open(
    uint64_t ns_window, uint32_t composite, uint32_t drawable_10bit, uint32_t hdr10,
    int32_t *err_code_out, uint8_t *err_ptr, size_t err_len) {
    (void)ns_window; (void)composite; (void)drawable_10bit; (void)hdr10;
    if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_UNSUPPORTED;
    set_unsup(err_ptr, err_len, "present_open");
    return NULL;
}

int32_t planck_darwin_present_device_handles(
    void *ctx, uint64_t *device_out, uint64_t *queue_out) {
    (void)ctx;
    if (device_out) *device_out = 0;
    if (queue_out) *queue_out = 0;
    return PLANCK_DARWIN_ERR_UNSUPPORTED;
}

int32_t planck_darwin_present_resize(
    void *ctx, uint32_t width, uint32_t height, uint8_t *err_ptr, size_t err_len) {
    (void)ctx; (void)width; (void)height;
    set_unsup(err_ptr, err_len, "present_resize");
    return PLANCK_DARWIN_ERR_UNSUPPORTED;
}

int32_t planck_darwin_present_set_direct(
    void *ctx, uint32_t direct, uint8_t *err_ptr, size_t err_len) {
    (void)ctx; (void)direct;
    set_unsup(err_ptr, err_len, "present_set_direct");
    return PLANCK_DARWIN_ERR_UNSUPPORTED;
}

int32_t planck_darwin_present_set_hdr10(
    void *ctx, uint32_t hdr10, float min_nits, float max_nits,
    float max_cll, float max_fall, uint8_t *err_ptr, size_t err_len) {
    (void)ctx; (void)hdr10; (void)min_nits; (void)max_nits; (void)max_cll; (void)max_fall;
    set_unsup(err_ptr, err_len, "present_set_hdr10");
    return PLANCK_DARWIN_ERR_UNSUPPORTED;
}

int32_t planck_darwin_present_set_overlay_atlas(
    void *ctx, const uint8_t *pix_ptr, size_t pix_len, uint32_t w, uint32_t h,
    uint8_t *err_ptr, size_t err_len) {
    (void)ctx; (void)pix_ptr; (void)pix_len; (void)w; (void)h;
    set_unsup(err_ptr, err_len, "present_set_overlay_atlas");
    return PLANCK_DARWIN_ERR_UNSUPPORTED;
}

int32_t planck_darwin_present_set_overlay(
    void *ctx, const planck_darwin_overlay_rect_t *rects_ptr, size_t rects_len,
    uint8_t *err_ptr, size_t err_len) {
    (void)ctx; (void)rects_ptr; (void)rects_len;
    set_unsup(err_ptr, err_len, "present_set_overlay");
    return PLANCK_DARWIN_ERR_UNSUPPORTED;
}

int32_t planck_darwin_present_follow(void *ctx) { (void)ctx; return 0; }
int32_t planck_darwin_window_set_direct(uint64_t w, uint32_t direct) { (void)w; (void)direct; return PLANCK_DARWIN_ERR_UNSUPPORTED; }
int32_t planck_darwin_window_direct_size(uint64_t w, uint32_t *w_out, uint32_t *h_out) { (void)w; (void)w_out; (void)h_out; return 0; }
int32_t planck_darwin_window_set_rest(
    uint64_t ns_window, const uint8_t *pix_ptr, size_t pix_len, uint32_t w, uint32_t h,
    const planck_darwin_overlay_rect_t *rects_ptr, size_t rects_len) {
    (void)ns_window; (void)pix_ptr; (void)pix_len; (void)w; (void)h; (void)rects_ptr; (void)rects_len;
    return PLANCK_DARWIN_ERR_UNSUPPORTED;
}

int32_t planck_darwin_present_texture(
    void *ctx, uint64_t texture, int64_t tag,
    int64_t *submitted_ns_out, int64_t *encoded_ns_out,
    uint8_t *err_ptr, size_t err_len) {
    (void)ctx; (void)texture; (void)tag;
    if (submitted_ns_out) *submitted_ns_out = 0;
    if (encoded_ns_out) *encoded_ns_out = 0;
    set_unsup(err_ptr, err_len, "present_texture");
    return PLANCK_DARWIN_ERR_UNSUPPORTED;
}

int32_t planck_darwin_present_iosurface(
    void *ctx, uint64_t iosurface, int64_t tag,
    int64_t *submitted_ns_out, int64_t *encoded_ns_out,
    uint8_t *err_ptr, size_t err_len) {
    (void)ctx; (void)iosurface; (void)tag;
    if (submitted_ns_out) *submitted_ns_out = 0;
    if (encoded_ns_out) *encoded_ns_out = 0;
    set_unsup(err_ptr, err_len, "present_iosurface");
    return PLANCK_DARWIN_ERR_UNSUPPORTED;
}

int32_t planck_darwin_present_drain_events(
    void *ctx, planck_darwin_present_event_t *events_ptr,
    size_t events_len, size_t *count_out) {
    (void)ctx; (void)events_ptr; (void)events_len;
    if (count_out) *count_out = 0;
    return PLANCK_DARWIN_ERR_UNSUPPORTED;
}

int32_t planck_darwin_present_info(
    void *ctx, uint32_t *screen_w_out, uint32_t *screen_h_out,
    int64_t *refresh_ns_out, uint32_t *is_direct_out, uint32_t *is_hdr10_out) {
    (void)ctx;
    if (screen_w_out) *screen_w_out = 0;
    if (screen_h_out) *screen_h_out = 0;
    if (refresh_ns_out) *refresh_ns_out = 0;
    if (is_direct_out) *is_direct_out = 0;
    if (is_hdr10_out) *is_hdr10_out = 0;
    return PLANCK_DARWIN_ERR_UNSUPPORTED;
}

void planck_darwin_present_close(void *ctx) { (void)ctx; }

void *planck_darwin_pyro_open(
    uint64_t mtl_device, uint64_t mtl_queue,
    const uint8_t *msl_src_ptr, size_t msl_src_len,
    uint32_t width, uint32_t height, uint32_t total_coef_words,
    const uint32_t *band_table_ptr, size_t band_table_len,
    uint32_t max_frame_bytes, uint32_t max_recs,
    int32_t *err_code_out, uint8_t *err_ptr, size_t err_len) {
    (void)mtl_device; (void)mtl_queue; (void)msl_src_ptr; (void)msl_src_len;
    (void)width; (void)height; (void)total_coef_words;
    (void)band_table_ptr; (void)band_table_len;
    (void)max_frame_bytes; (void)max_recs;
    if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_UNSUPPORTED;
    set_unsup(err_ptr, err_len, "pyro_open");
    return NULL;
}

int32_t planck_darwin_pyro_aim(void *ctx, uint64_t mtl_queue, uint32_t busy, uint64_t *texture_out) {
    (void)ctx; (void)mtl_queue; (void)busy;
    if (texture_out) *texture_out = 0;
    return PLANCK_DARWIN_ERR_UNSUPPORTED;
}

int32_t planck_darwin_pyro_decode(
    void *ctx, const uint8_t *up_ptr, size_t up_len,
    const planck_darwin_pyro_rec_t *recs_ptr, size_t recs_len,
    const planck_darwin_pyro_dispatch_t *steps_ptr, size_t steps_len,
    uint64_t *iosurface_out, uint32_t *slot_out,
    uint8_t *err_ptr, size_t err_len) {
    (void)ctx; (void)up_ptr; (void)up_len;
    (void)recs_ptr; (void)recs_len; (void)steps_ptr; (void)steps_len;
    if (iosurface_out) *iosurface_out = 0;
    if (slot_out) *slot_out = 0;
    set_unsup(err_ptr, err_len, "pyro_decode");
    return PLANCK_DARWIN_ERR_UNSUPPORTED;
}

int32_t planck_darwin_pyro_wait(
    void *ctx, uint32_t slot, double *gpu_secs_out,
    uint8_t *err_ptr, size_t err_len) {
    (void)ctx; (void)slot;
    if (gpu_secs_out) *gpu_secs_out = 0.0;
    set_unsup(err_ptr, err_len, "pyro_wait");
    return PLANCK_DARWIN_ERR_UNSUPPORTED;
}

int32_t planck_darwin_pyro_read(void *ctx, uint32_t slot, uint8_t *out, size_t cap) {
    (void)ctx; (void)slot; (void)out; (void)cap;
    return PLANCK_DARWIN_ERR_UNSUPPORTED;
}

void planck_darwin_pyro_close(void *ctx) { (void)ctx; }
