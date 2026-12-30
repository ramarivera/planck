// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0
//
// Portable C11 non-Windows stub for `planck.encode_vpl`.
// Returns structured `PLANCK_VPL_ERR_UNSUPPORTED_PLATFORM` (-100) on Linux/macOS.

#include <stddef.h>
#include <stdint.h>
#include <string.h>

enum {
    PLANCK_VPL_ERR_UNSUPPORTED_PLATFORM = -100,
};

static void write_unsupported(uint8_t *err_buf, size_t err_len) {
    static const char msg[] = "vpl: Intel oneVPL encoding requires Windows (libvpl.dll)";
    if (!err_buf || err_len == 0) {
        return;
    }
    size_t n = sizeof(msg) - 1;
    if (n >= err_len) {
        n = err_len - 1;
    }
    memcpy(err_buf, msg, n);
    err_buf[n] = '\0';
}

int32_t planck_vpl_is_windows(void) {
    return 0;
}

int32_t planck_vpl_runtime_available(void) {
    return 0;
}

int32_t planck_vpl_probe_summary(
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    int32_t *status_out,
    uint8_t *err_buf,
    size_t err_len
) {
    (void)out_buf;
    (void)out_cap;
    if (out_len) *out_len = 0;
    if (status_out) *status_out = 0;
    write_unsupported(err_buf, err_len);
    return PLANCK_VPL_ERR_UNSUPPORTED_PLATFORM;
}

int32_t planck_vpl_probe_hevc(
    uint64_t adapter_luid,
    uint32_t *caps,
    size_t caps_len,
    int32_t *status_out,
    uint8_t *err_buf,
    size_t err_len
) {
    (void)adapter_luid;
    (void)caps;
    (void)caps_len;
    if (status_out) *status_out = 0;
    write_unsupported(err_buf, err_len);
    return PLANCK_VPL_ERR_UNSUPPORTED_PLATFORM;
}

int32_t planck_vpl_open(
    uint64_t d3d11_device,
    uint64_t adapter_luid,
    const uint8_t *video_param,
    size_t video_param_len,
    const uint8_t *ext_co,
    size_t ext_co_len,
    const uint8_t *ext_co3,
    size_t ext_co3_len,
    const uint8_t *ext_vsi,
    size_t ext_vsi_len,
    uint32_t width,
    uint32_t height,
    uint32_t *brc_mult_out,
    uint64_t *handle_out,
    int32_t *status_out,
    uint8_t *err_buf,
    size_t err_len
) {
    (void)d3d11_device;
    (void)adapter_luid;
    (void)video_param;
    (void)video_param_len;
    (void)ext_co;
    (void)ext_co_len;
    (void)ext_co3;
    (void)ext_co3_len;
    (void)ext_vsi;
    (void)ext_vsi_len;
    (void)width;
    (void)height;
    if (brc_mult_out) *brc_mult_out = 0;
    if (handle_out) *handle_out = 0;
    if (status_out) *status_out = 0;
    write_unsupported(err_buf, err_len);
    return PLANCK_VPL_ERR_UNSUPPORTED_PLATFORM;
}

int32_t planck_vpl_encode_surface(
    uint64_t handle,
    uint64_t d3d11_texture,
    int64_t pts,
    uint32_t force_key,
    uint32_t *keyframe_out,
    int64_t *out_pts_out,
    size_t *coded_len_out,
    int32_t *status_out,
    uint8_t *err_buf,
    size_t err_len
) {
    (void)handle;
    (void)d3d11_texture;
    (void)pts;
    (void)force_key;
    if (keyframe_out) *keyframe_out = 0;
    if (out_pts_out) *out_pts_out = 0;
    if (coded_len_out) *coded_len_out = 0;
    if (status_out) *status_out = 0;
    write_unsupported(err_buf, err_len);
    return PLANCK_VPL_ERR_UNSUPPORTED_PLATFORM;
}

int32_t planck_vpl_copy_output(
    uint64_t handle,
    uint8_t *dst,
    size_t dst_len
) {
    (void)handle;
    (void)dst;
    (void)dst_len;
    return PLANCK_VPL_ERR_UNSUPPORTED_PLATFORM;
}

int32_t planck_vpl_set_bitrate(
    uint64_t handle,
    uint32_t target_kbps_scaled,
    int32_t *status_out,
    uint8_t *err_buf,
    size_t err_len
) {
    (void)handle;
    (void)target_kbps_scaled;
    if (status_out) *status_out = 0;
    write_unsupported(err_buf, err_len);
    return PLANCK_VPL_ERR_UNSUPPORTED_PLATFORM;
}

void planck_vpl_close(uint64_t handle) {
    (void)handle;
}
