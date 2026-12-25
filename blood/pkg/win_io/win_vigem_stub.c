/* Copyright 2026 Planck Contributors. Licensed under Apache-2.0. */
/* Portable non-Windows C11 stubs for `planck.win_io` ViGEmBus & XInput symbols. */

#include "win_io_shim.h"
#include <string.h>

static void win_vg_stub_unsup(uint8_t *err_ptr, size_t err_len, const char *op) {
    if (!err_ptr || err_len == 0) {
        return;
    }
    const char *prefix = "Windows ViGEmBus/XInput unavailable on this platform: ";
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

int32_t planck_winio_vigem_is_installed(uint32_t *installed_out) {
    if (installed_out) {
        *installed_out = 0;
    }
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

void *planck_winio_vigem_open(
    int32_t *err_code_out, uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    if (err_code_out) {
        *err_code_out = PLANCK_WIN_ERR_UNSUPPORTED;
    }
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    win_vg_stub_unsup(err_ptr, err_len, "vigem_open");
    return NULL;
}

int32_t planck_winio_vigem_plug(
    void *bus_ctx, uint32_t target_type, uint16_t vid, uint16_t pid,
    uint32_t *serial_out, uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    (void)bus_ctx;
    (void)target_type;
    (void)vid;
    (void)pid;
    if (serial_out) {
        *serial_out = 0;
    }
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    win_vg_stub_unsup(err_ptr, err_len, "vigem_plug");
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_winio_vigem_submit_raw(
    void *bus_ctx, uint32_t ioctl_code, const uint8_t *report_ptr, size_t report_len,
    uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    (void)bus_ctx;
    (void)ioctl_code;
    (void)report_ptr;
    (void)report_len;
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    win_vg_stub_unsup(err_ptr, err_len, "vigem_submit_raw");
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_winio_vigem_poll_rumble(
    void *bus_ctx, uint32_t serial, uint32_t is_ds4,
    uint8_t *large_out, uint8_t *small_out, uint32_t *has_event_out,
    uint32_t timeout_ms, uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    (void)bus_ctx;
    (void)serial;
    (void)is_ds4;
    (void)timeout_ms;
    if (large_out) {
        *large_out = 0;
    }
    if (small_out) {
        *small_out = 0;
    }
    if (has_event_out) {
        *has_event_out = 0;
    }
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    win_vg_stub_unsup(err_ptr, err_len, "vigem_poll_rumble");
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_winio_vigem_unplug(
    void *bus_ctx, uint32_t serial, uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    (void)bus_ctx;
    (void)serial;
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    win_vg_stub_unsup(err_ptr, err_len, "vigem_unplug");
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

void planck_winio_vigem_close(void *bus_ctx) {
    (void)bus_ctx;
}

void *planck_winio_xinput_open(
    int32_t *err_code_out, uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    if (err_code_out) {
        *err_code_out = PLANCK_WIN_ERR_UNSUPPORTED;
    }
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    win_vg_stub_unsup(err_ptr, err_len, "xinput_open");
    return NULL;
}

int32_t planck_winio_xinput_controllers(
    void *ctx, planck_winio_xinput_info_t *out_ptr, size_t out_len, size_t *count_out) {
    (void)ctx;
    (void)out_ptr;
    (void)out_len;
    if (count_out) {
        *count_out = 0;
    }
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_winio_xinput_read(
    void *ctx, uint32_t slot, planck_winio_xinput_state_t *state_out,
    uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    (void)ctx;
    (void)slot;
    if (state_out) {
        memset(state_out, 0, sizeof(*state_out));
    }
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    win_vg_stub_unsup(err_ptr, err_len, "xinput_read");
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_winio_xinput_rumble(
    void *ctx, uint32_t slot, uint16_t left_motor, uint16_t right_motor,
    uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    (void)ctx;
    (void)slot;
    (void)left_motor;
    (void)right_motor;
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    win_vg_stub_unsup(err_ptr, err_len, "xinput_rumble");
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

void planck_winio_xinput_close(void *ctx) {
    (void)ctx;
}
