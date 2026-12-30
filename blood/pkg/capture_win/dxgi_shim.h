// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

// Narrow C11 ABI header for `planck.capture_win`, implemented by
// `dxgi_windows_shim.c` on Windows (`_WIN32`) and `dxgi_stub.c` on non-Windows.

#ifndef PLANCK_DXGI_SHIM_H
#define PLANCK_DXGI_SHIM_H

#include <stddef.h>
#include <stdint.h>

enum {
    PLANCK_DXGI_OK = 0,
    PLANCK_DXGI_ERR_INVALID_ARG = -1,
    PLANCK_DXGI_ERR_TIMEOUT = -2,
    PLANCK_DXGI_ERR_ACCESS_LOST = -3,
    PLANCK_DXGI_ERR_OS = -4,
    PLANCK_DXGI_ERR_CURSOR_DESKTOP = -5,
    PLANCK_DXGI_ERR_UNSUPPORTED = -100,
};

// System cursor state and owned bitmap copies. Positive bitmap result is required capacity.
int32_t planck_dxgi_cursor_read(int32_t *state, size_t count, uint64_t *handle);
// The foreground window, its process and the DPI at a desktop point. Zero off Windows.
void planck_dxgi_cursor_context(int32_t x, int32_t y, uint64_t *hwnd, uint32_t *pid, int32_t *dpi);
int32_t planck_dxgi_cursor_bitmap(uint64_t handle, int32_t x, int32_t y,
                                  int32_t *meta, size_t count, uint8_t *buf, size_t cap);

// Platform probe.
int32_t planck_dxgi_is_windows(void);

// High-resolution QPC clock with exact integer nanosecond conversion.
int32_t planck_dxgi_qpc_freq(int64_t *freq_out);
int32_t planck_dxgi_qpc_now_ns(uint64_t *ns_out);
int32_t planck_dxgi_qpc_ticks_to_ns(int64_t ticks, uint64_t *ns_out);

// GDI display mode (`EnumDisplaySettingsW` -> DEVMODEW position, size, Hz).
int32_t planck_dxgi_gdi_mode(
    const uint8_t *gdi_name,
    size_t gdi_len,
    int32_t *x_out,
    int32_t *y_out,
    uint32_t *w_out,
    uint32_t *h_out,
    uint32_t *hz_out,
    uint32_t *winerr_out
);

// Desktop Duplication frame acquisition: acquires next frame, extracts
// `ID3D11Texture2D` (releasing `IDXGIResource` on failure), and optionally
// reads dirty rectangles (`[x, y, w, h]` per rect).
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
);

// Releases acquired texture/resource COM refs (if non-zero) and calls
// `IDXGIOutputDuplication::ReleaseFrame`.
int32_t planck_dxgi_release_frame(
    uint64_t dup,
    uint64_t tex,
    uint64_t res,
    uint32_t *hr_out
);

// Copies a GPU texture into a staging texture, maps for CPU read, copies row
// data into `out_buf`, and unmaps.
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
);

int32_t planck_dxgi_save_frame(uint64_t source, uint64_t *saved);

#endif // PLANCK_DXGI_SHIM_H
