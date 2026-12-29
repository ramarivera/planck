/* Copyright 2026 Planck Contributors. Licensed under Apache-2.0. */
/* Portable non-Windows C11 stubs for `planck.win_io` input, SAS, hook & pointer grab. */

#include "win_io_shim.h"
#include <string.h>

static void win_in_stub_unsup(uint8_t *err_ptr, size_t err_len, const char *op) {
    if (!err_ptr || err_len == 0) {
        return;
    }
    const char *prefix = "Windows Win32 input unavailable on this platform: ";
    size_t plen = strlen(prefix);
    size_t olen = op ? strlen(op) : 0;
    size_t pos = 0;
    for (size_t i = 0; i < plen && pos + 1 < err_len; i++) {
        err_ptr[pos++] = (uint8_t)prefix[i];
    }
    for (size_t i = 0; i < olen && pos + 1 < err_len; i++) {
        err_ptr[pos++] = (uint8_t)op[i];
    }
    err_ptr[pos] = 0;
}

int32_t planck_winio_window_key_down(uint16_t vk) { (void)vk; return 0; }

int32_t planck_winio_input_get_repeat_params(
    uint32_t *delay_val_out, uint32_t *speed_val_out,
    uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    if (delay_val_out) {
        *delay_val_out = 0;
    }
    if (speed_val_out) {
        *speed_val_out = 0;
    }
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    win_in_stub_unsup(err_ptr, err_len, "input_get_repeat_params");
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_winio_input_send_key(
    uint16_t vk, uint16_t scan, uint32_t flags, uint64_t extra_info,
    uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    (void)vk;
    (void)scan;
    (void)flags;
    (void)extra_info;
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    win_in_stub_unsup(err_ptr, err_len, "input_send_key");
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_winio_input_send_mouse(
    int32_t dx, int32_t dy, uint32_t mouse_data, uint32_t flags, uint64_t extra_info,
    uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    (void)dx;
    (void)dy;
    (void)mouse_data;
    (void)flags;
    (void)extra_info;
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    win_in_stub_unsup(err_ptr, err_len, "input_send_mouse");
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_winio_input_send_sas(
    uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    win_in_stub_unsup(err_ptr, err_len, "input_send_sas");
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

void *planck_winio_input_hook_open(
    uint64_t target_hwnd, int32_t *err_code_out, uint32_t *win32_err_out,
    uint8_t *err_ptr, size_t err_len) {
    (void)target_hwnd;
    if (err_code_out) {
        *err_code_out = PLANCK_WIN_ERR_UNSUPPORTED;
    }
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    win_in_stub_unsup(err_ptr, err_len, "input_hook_open");
    return NULL;
}

int32_t planck_winio_input_hook_poll(
    void *ctx, planck_winio_llhook_event_t *events_out, size_t events_cap,
    size_t *count_out, uint32_t timeout_ms) {
    (void)ctx;
    (void)events_out;
    (void)events_cap;
    (void)timeout_ms;
    if (count_out) {
        *count_out = 0;
    }
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

void planck_winio_input_hook_close(void *ctx) {
    (void)ctx;
}

int32_t planck_winio_input_clip_cursor(
    uint32_t has_rect, int32_t left, int32_t top, int32_t right, int32_t bottom,
    uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    (void)has_rect;
    (void)left;
    (void)top;
    (void)right;
    (void)bottom;
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    win_in_stub_unsup(err_ptr, err_len, "input_clip_cursor");
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_winio_input_set_cursor_pos(
    int32_t x, int32_t y, uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    (void)x;
    (void)y;
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    win_in_stub_unsup(err_ptr, err_len, "input_set_cursor_pos");
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_winio_input_show_cursor(uint32_t show, int32_t *display_count_out) {
    (void)show;
    if (display_count_out) {
        *display_count_out = 0;
    }
    return PLANCK_WIN_ERR_UNSUPPORTED;
}
