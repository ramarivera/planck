/* Copyright 2026 Planck Contributors. Licensed under Apache-2.0. */
/* Portable non-Windows C11 stubs for `planck.win_io` Win32 clipboard symbols. */

#include "win_io_shim.h"
#include <string.h>

static void win_clip_stub_unsup(uint8_t *err_ptr, size_t err_len, const char *op) {
    if (!err_ptr || err_len == 0) {
        return;
    }
    const char *prefix = "Windows Win32 clipboard unavailable on this platform: ";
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

void *planck_winio_clip_open(
    int32_t *err_code_out, uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    if (err_code_out) {
        *err_code_out = PLANCK_WIN_ERR_UNSUPPORTED;
    }
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    win_clip_stub_unsup(err_ptr, err_len, "clip_open");
    return NULL;
}

int32_t planck_winio_clip_sequence(void *ctx, uint32_t *seq_out) {
    (void)ctx;
    if (seq_out) {
        *seq_out = 0;
    }
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_winio_clip_read(
    void *ctx, uint32_t max_bytes, uint8_t *out_ptr, size_t out_cap,
    size_t *out_len, uint64_t *reported_size_out, uint32_t *fmt_out,
    uint32_t *has_item_out, uint8_t *err_ptr, size_t err_len) {
    (void)ctx;
    (void)max_bytes;
    (void)out_ptr;
    (void)out_cap;
    if (out_len) {
        *out_len = 0;
    }
    if (reported_size_out) {
        *reported_size_out = 0;
    }
    if (fmt_out) {
        *fmt_out = 0;
    }
    if (has_item_out) {
        *has_item_out = 0;
    }
    win_clip_stub_unsup(err_ptr, err_len, "clip_read");
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_winio_clip_write_text(
    void *ctx, const uint8_t *utf16_ptr, size_t utf16_len,
    uint32_t *seq_after_out, uint8_t *err_ptr, size_t err_len) {
    (void)ctx;
    (void)utf16_ptr;
    (void)utf16_len;
    if (seq_after_out) {
        *seq_after_out = 0;
    }
    win_clip_stub_unsup(err_ptr, err_len, "clip_write_text");
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_winio_clip_write_image(
    void *ctx, const uint8_t *png_ptr, size_t png_len,
    const uint8_t *dib_ptr, size_t dib_len,
    uint32_t *seq_after_out, uint8_t *err_ptr, size_t err_len) {
    (void)ctx;
    (void)png_ptr;
    (void)png_len;
    (void)dib_ptr;
    (void)dib_len;
    if (seq_after_out) {
        *seq_after_out = 0;
    }
    win_clip_stub_unsup(err_ptr, err_len, "clip_write_image");
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_winio_clip_poll_changed(
    void *ctx, uint32_t timeout_ms, uint32_t *changed_out, uint32_t *seq_out) {
    (void)ctx;
    (void)timeout_ms;
    if (changed_out) {
        *changed_out = 0;
    }
    if (seq_out) {
        *seq_out = 0;
    }
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

void planck_winio_clip_close(void *ctx) {
    (void)ctx;
}
