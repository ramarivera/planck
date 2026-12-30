/* Copyright 2026 Planck Contributors. Licensed under Apache-2.0. */
/* Portable non-Apple C11 stubs for `darwin_input_shim` (CGEvent & IOHIDManager). */

#include "darwin_io_shim.h"
#include <string.h>

static void set_unsup(uint8_t *err_ptr, size_t err_len, const char *op) {
    if (!err_ptr || err_len == 0) return;
    const char *prefix = "macOS CoreGraphics/IOHIDManager unavailable on this platform: ";
    size_t plen = strlen(prefix);
    size_t olen = op ? strlen(op) : 0;
    size_t pos = 0;
    for (size_t i = 0; i < plen && pos + 1 < err_len; i++) err_ptr[pos++] = (uint8_t)prefix[i];
    for (size_t i = 0; i < olen && pos + 1 < err_len; i++) err_ptr[pos++] = (uint8_t)op[i];
    err_ptr[pos] = 0;
}

int32_t planck_darwin_input_is_trusted(uint32_t *trusted_out) {
    if (trusted_out) *trusted_out = 0;
    return PLANCK_DARWIN_ERR_UNSUPPORTED;
}

int32_t planck_darwin_input_display_bounds(
    uint32_t display_id,
    double *x_out, double *y_out, double *w_out, double *h_out,
    uint8_t *err_ptr, size_t err_len) {
    (void)display_id;
    if (x_out) *x_out = 0.0;
    if (y_out) *y_out = 0.0;
    if (w_out) *w_out = 0.0;
    if (h_out) *h_out = 0.0;
    set_unsup(err_ptr, err_len, "input_display_bounds");
    return PLANCK_DARWIN_ERR_UNSUPPORTED;
}

int32_t planck_darwin_input_main_display_pixel_mode(
    uint32_t *pixel_w_out, uint32_t *pixel_h_out,
    double *scale_out, double *refresh_hz_out,
    uint8_t *err_ptr, size_t err_len) {
    if (pixel_w_out) *pixel_w_out = 0u;
    if (pixel_h_out) *pixel_h_out = 0u;
    if (scale_out) *scale_out = 1.0;
    if (refresh_hz_out) *refresh_hz_out = 0.0;
    set_unsup(err_ptr, err_len, "input_main_display_pixel_mode");
    return PLANCK_DARWIN_ERR_UNSUPPORTED;
}

double planck_darwin_display_headroom(void) { return 1.0; }

int32_t planck_darwin_input_cursor_location(
    double *x_out, double *y_out, uint8_t *err_ptr, size_t err_len) {
    if (x_out) *x_out = 0.0;
    if (y_out) *y_out = 0.0;
    set_unsup(err_ptr, err_len, "input_cursor_location");
    return PLANCK_DARWIN_ERR_UNSUPPORTED;
}

void *planck_darwin_input_open(int32_t *err_code_out, uint8_t *err_ptr, size_t err_len) {
    if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_UNSUPPORTED;
    set_unsup(err_ptr, err_len, "input_open");
    return NULL;
}

int32_t planck_darwin_input_post_key(
    void *ctx, uint16_t mac_keycode, uint32_t down, uint64_t cg_flags,
    uint32_t is_repeat, int64_t marker, uint8_t *err_ptr, size_t err_len) {
    (void)ctx; (void)mac_keycode; (void)down; (void)cg_flags; (void)is_repeat; (void)marker;
    set_unsup(err_ptr, err_len, "input_post_key");
    return PLANCK_DARWIN_ERR_UNSUPPORTED;
}

int32_t planck_darwin_input_post_mouse(
    void *ctx, uint32_t cg_event_type, double x, double y, uint32_t button,
    int64_t click_state, int64_t dx, int64_t dy, int64_t marker,
    uint8_t *err_ptr, size_t err_len) {
    (void)ctx; (void)cg_event_type; (void)x; (void)y; (void)button;
    (void)click_state; (void)dx; (void)dy; (void)marker;
    set_unsup(err_ptr, err_len, "input_post_mouse");
    return PLANCK_DARWIN_ERR_UNSUPPORTED;
}

int32_t planck_darwin_input_post_scroll(
    void *ctx, int32_t wheel1_y, int32_t wheel2_x, int64_t marker,
    uint8_t *err_ptr, size_t err_len) {
    (void)ctx; (void)wheel1_y; (void)wheel2_x; (void)marker;
    set_unsup(err_ptr, err_len, "input_post_scroll");
    return PLANCK_DARWIN_ERR_UNSUPPORTED;
}

void planck_darwin_input_close(void *ctx) { (void)ctx; }

void *planck_darwin_hid_open(int32_t *err_code_out, uint8_t *err_ptr, size_t err_len) {
    if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_UNSUPPORTED;
    set_unsup(err_ptr, err_len, "hid_open");
    return NULL;
}

int32_t planck_darwin_hid_list_devices(
    void *ctx, uint8_t *out_ptr, size_t out_len, size_t *needed_out,
    uint8_t *err_ptr, size_t err_len) {
    (void)ctx; (void)out_ptr; (void)out_len;
    if (needed_out) *needed_out = 0;
    set_unsup(err_ptr, err_len, "hid_list_devices");
    return PLANCK_DARWIN_ERR_UNSUPPORTED;
}

int32_t planck_darwin_hid_device_elements(
    void *ctx, uint64_t dev_handle, planck_darwin_hid_elem_t *elems_ptr,
    size_t elems_len, size_t *count_out, uint8_t *err_ptr, size_t err_len) {
    (void)ctx; (void)dev_handle; (void)elems_ptr; (void)elems_len;
    if (count_out) *count_out = 0;
    set_unsup(err_ptr, err_len, "hid_device_elements");
    return PLANCK_DARWIN_ERR_UNSUPPORTED;
}

int32_t planck_darwin_hid_poll_values(
    void *ctx, uint64_t dev_handle, const uint64_t *elem_handles_ptr,
    size_t elem_handles_len, int32_t *values_ptr, size_t values_len,
    uint8_t *err_ptr, size_t err_len) {
    (void)ctx; (void)dev_handle; (void)elem_handles_ptr; (void)elem_handles_len;
    (void)values_ptr; (void)values_len;
    set_unsup(err_ptr, err_len, "hid_poll_values");
    return PLANCK_DARWIN_ERR_UNSUPPORTED;
}

int32_t planck_darwin_hid_set_report(
    void *ctx, uint64_t dev_handle, uint8_t report_id,
    const uint8_t *report_ptr, size_t report_len,
    uint8_t *err_ptr, size_t err_len) {
    (void)ctx; (void)dev_handle; (void)report_id; (void)report_ptr; (void)report_len;
    set_unsup(err_ptr, err_len, "hid_set_report");
    return PLANCK_DARWIN_ERR_UNSUPPORTED;
}

void planck_darwin_hid_close(void *ctx) { (void)ctx; }
