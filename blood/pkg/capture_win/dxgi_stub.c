// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

// Portable C11 non-Windows stub implementing `dxgi_shim.h`.

#include "dxgi_shim.h"

int32_t planck_dxgi_is_windows(void) {
    return 0;
}

int32_t planck_dxgi_qpc_freq(int64_t *freq_out) {
    if (freq_out) {
        *freq_out = 0;
    }
    return PLANCK_DXGI_ERR_UNSUPPORTED;
}

int32_t planck_dxgi_qpc_now_ns(uint64_t *ns_out) {
    if (ns_out) {
        *ns_out = 0;
    }
    return PLANCK_DXGI_ERR_UNSUPPORTED;
}

int32_t planck_dxgi_qpc_ticks_to_ns(int64_t ticks, uint64_t *ns_out) {
    (void)ticks;
    if (ns_out) {
        *ns_out = 0;
    }
    return PLANCK_DXGI_ERR_UNSUPPORTED;
}

int32_t planck_dxgi_gdi_mode(
    const uint8_t *gdi_name,
    size_t gdi_len,
    int32_t *x_out,
    int32_t *y_out,
    uint32_t *w_out,
    uint32_t *h_out,
    uint32_t *hz_out,
    uint32_t *winerr_out
) {
    (void)gdi_name;
    (void)gdi_len;
    if (x_out) {
        *x_out = 0;
    }
    if (y_out) {
        *y_out = 0;
    }
    if (w_out) {
        *w_out = 0;
    }
    if (h_out) {
        *h_out = 0;
    }
    if (hz_out) {
        *hz_out = 0;
    }
    if (winerr_out) {
        *winerr_out = 0;
    }
    return PLANCK_DXGI_ERR_UNSUPPORTED;
}

int32_t planck_dxgi_acquire_frame(
    uint64_t dup,
    uint32_t timeout_ms,
    int64_t *last_present_qpc_out,
    int64_t *last_mouse_qpc_out,
    uint32_t *accum_frames_out,
    int32_t *ptr_visible_out,
    int32_t *ptr_x_out,
    int32_t *ptr_y_out,
    uint64_t *res_out,
    uint64_t *tex_out,
    int32_t *dirty_xywh_out,
    size_t dirty_xywh_cap,
    size_t *dirty_rects_out,
    uint32_t *hr_out
) {
    (void)dup;
    (void)timeout_ms;
    (void)dirty_xywh_out;
    (void)dirty_xywh_cap;
    if (last_present_qpc_out) {
        *last_present_qpc_out = 0;
    }
    if (last_mouse_qpc_out) {
        *last_mouse_qpc_out = 0;
    }
    if (accum_frames_out) {
        *accum_frames_out = 0;
    }
    if (ptr_visible_out) {
        *ptr_visible_out = 0;
    }
    if (ptr_x_out) {
        *ptr_x_out = 0;
    }
    if (ptr_y_out) {
        *ptr_y_out = 0;
    }
    if (res_out) {
        *res_out = 0;
    }
    if (tex_out) {
        *tex_out = 0;
    }
    if (dirty_rects_out) {
        *dirty_rects_out = 0;
    }
    if (hr_out) {
        *hr_out = 0;
    }
    return PLANCK_DXGI_ERR_UNSUPPORTED;
}

int32_t planck_dxgi_release_frame(
    uint64_t dup,
    uint64_t tex,
    uint64_t res,
    uint32_t *hr_out
) {
    (void)dup;
    (void)tex;
    (void)res;
    if (hr_out) {
        *hr_out = 0;
    }
    return PLANCK_DXGI_ERR_UNSUPPORTED;
}

int32_t planck_dxgi_copy_staging(
    uint64_t ctx,
    uint64_t dst_staging,
    uint64_t src_tex,
    uint32_t width_bytes,
    uint32_t height,
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    uint32_t *hr_out
) {
    (void)ctx;
    (void)dst_staging;
    (void)src_tex;
    (void)width_bytes;
    (void)height;
    (void)out_buf;
    (void)out_cap;
    if (out_len) {
        *out_len = 0;
    }
    if (hr_out) {
        *hr_out = 0;
    }
    return PLANCK_DXGI_ERR_UNSUPPORTED;
}

int32_t planck_dxgi_save_frame(uint64_t source, uint64_t *saved) {
    (void)source;
    (void)saved;
    return PLANCK_DXGI_ERR_UNSUPPORTED;
}
