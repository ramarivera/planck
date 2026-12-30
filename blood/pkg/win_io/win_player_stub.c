/* Copyright 2026 Planck Contributors. Licensed under Apache-2.0. */
/* Portable non-Windows C11 stubs for `planck.win_io` D3D11/DXGI player surface. */

#include "win_io_shim.h"
#include <string.h>

void *planck_winio_player_open_video(
    uint64_t hwnd, uint64_t device, planck_winio_player_info_t *info_out) {
    (void)hwnd;
    (void)device;
    (void)info_out;
    return NULL;
}

static void win_pl_surf_unsup(uint8_t *err_ptr, size_t err_len, const char *op) {
    if (!err_ptr || err_len == 0) {
        return;
    }
    const char *prefix = "Windows D3D11/DXGI player surface unavailable on this platform: ";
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

void *planck_winio_player_open(
    uint64_t hwnd, uint32_t composite, planck_winio_player_info_t *info_out,
    int32_t *err_code_out, uint32_t *hr_out, uint8_t *err_ptr, size_t err_len) {
    (void)hwnd;
    (void)composite;
    if (info_out) {
        memset(info_out, 0, sizeof(*info_out));
    }
    if (err_code_out) {
        *err_code_out = PLANCK_WIN_ERR_UNSUPPORTED;
    }
    if (hr_out) {
        *hr_out = 0;
    }
    win_pl_surf_unsup(err_ptr, err_len, "player_open");
    return NULL;
}

int32_t planck_winio_player_present_slice(
    void *ctx, uint64_t texture_ptr, uint32_t subresource_slice, uint64_t sample,
    uint32_t width, uint32_t height, uint32_t sync_interval, uint32_t present_flags,
    uint32_t *hr_out, uint8_t *err_ptr, size_t err_len) {
    (void)ctx;
    (void)texture_ptr;
    (void)subresource_slice;
    (void)sample;
    (void)width;
    (void)height;
    (void)sync_interval;
    (void)present_flags;
    if (hr_out) {
        *hr_out = 0;
    }
    win_pl_surf_unsup(err_ptr, err_len, "player_present_slice");
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_winio_player_resize(
    void *ctx, uint32_t width, uint32_t height,
    uint32_t *hr_out, uint8_t *err_ptr, size_t err_len) {
    (void)ctx;
    (void)width;
    (void)height;
    if (hr_out) {
        *hr_out = 0;
    }
    win_pl_surf_unsup(err_ptr, err_len, "player_resize");
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_winio_player_present_tracked(
    void *ctx, uint64_t texture_ptr, uint32_t subresource_slice, uint64_t sample,
    uint32_t width, uint32_t height, uint32_t sync_interval, uint32_t present_flags,
    uint64_t frame_id, uint32_t *hr_out, uint8_t *err_ptr, size_t err_len) {
    (void)frame_id;
    return planck_winio_player_present_slice(
        ctx, texture_ptr, subresource_slice, sample, width, height,
        sync_interval, present_flags, hr_out, err_ptr, err_len);
}

int32_t planck_winio_player_poll_presentation(
    void *ctx, uint64_t *frame_id_out, int64_t *refresh_qpc_out,
    int64_t *qpc_frequency_out) {
    (void)ctx;
    if (frame_id_out) *frame_id_out = 0;
    if (refresh_qpc_out) *refresh_qpc_out = 0;
    if (qpc_frequency_out) *qpc_frequency_out = 0;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_winio_player_window_dpi(uint64_t hwnd, uint32_t *dpi_out) {
    (void)hwnd;
    if (dpi_out) {
        *dpi_out = 96u;
    }
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

void planck_winio_player_close(void *ctx) {
    (void)ctx;
}
