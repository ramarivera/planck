// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0
//
// Portable C11 non-Windows stub for `planck.encode_amf`.
// Returns structured `PLANCK_AMF_ERR_UNSUPPORTED_PLATFORM` (-100) on Linux/macOS.

#include <stddef.h>
#include <stdint.h>
#include <string.h>

enum {
    PLANCK_AMF_ERR_UNSUPPORTED_PLATFORM = -100,
};

static void write_unsupported(uint8_t *err_buf, size_t err_len) {
    static const char msg[] = "amf: AMD AMF encoding requires Windows (amfrt64.dll)";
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

int32_t planck_amf_is_windows(void) {
    return 0;
}

int32_t planck_amf_query_version(
    uint64_t *version_out,
    int32_t *status_out,
    uint8_t *err_buf,
    size_t err_len
) {
    if (version_out) *version_out = 0;
    if (status_out) *status_out = 0;
    write_unsupported(err_buf, err_len);
    return PLANCK_AMF_ERR_UNSUPPORTED_PLATFORM;
}

int32_t planck_amf_probe_codec(
    uint64_t d3d11_device,
    uint32_t codec_id,
    int32_t *accel_out,
    int64_t *max_bitrate_out,
    int64_t *max_profile_out,
    int64_t *streams_out,
    int64_t *hw_instances_out,
    int64_t *max_throughput_out,
    uint32_t *slice_output_out,
    int32_t *min_w_out,
    int32_t *max_w_out,
    int32_t *min_h_out,
    int32_t *max_h_out,
    int32_t *formats_out,
    size_t formats_cap,
    uint32_t *formats_len_out,
    int32_t *status_out,
    uint8_t *err_buf,
    size_t err_len
) {
    (void)d3d11_device;
    (void)codec_id;
    (void)formats_out;
    (void)formats_cap;
    if (accel_out) *accel_out = 0;
    if (max_bitrate_out) *max_bitrate_out = 0;
    if (max_profile_out) *max_profile_out = 0;
    if (streams_out) *streams_out = 0;
    if (hw_instances_out) *hw_instances_out = 0;
    if (max_throughput_out) *max_throughput_out = 0;
    if (slice_output_out) *slice_output_out = 0;
    if (min_w_out) *min_w_out = 0;
    if (max_w_out) *max_w_out = 0;
    if (min_h_out) *min_h_out = 0;
    if (max_h_out) *max_h_out = 0;
    if (formats_len_out) *formats_len_out = 0;
    if (status_out) *status_out = 0;
    write_unsupported(err_buf, err_len);
    return PLANCK_AMF_ERR_UNSUPPORTED_PLATFORM;
}

int32_t planck_amf_open(
    uint64_t d3d11_device,
    uint32_t codec_id,
    int32_t surface_format,
    uint32_t width,
    uint32_t height,
    const uint8_t *names, size_t names_len,
    const uint32_t *kinds, size_t kinds_len,
    const int64_t *values, size_t values_len,
    uint64_t *handle_out,
    int32_t *status_out,
    uint8_t *err_buf,
    size_t err_len
) {
    (void)d3d11_device; (void)codec_id; (void)surface_format; (void)width; (void)height;
    (void)names; (void)names_len; (void)kinds; (void)kinds_len; (void)values; (void)values_len;
    if (handle_out) *handle_out = 0;
    if (status_out) *status_out = 0;
    write_unsupported(err_buf, err_len);
    return PLANCK_AMF_ERR_UNSUPPORTED_PLATFORM;
}

int32_t planck_amf_encode_surface(
    uint64_t handle,
    uint64_t d3d11_texture,
    int64_t pts,
    uint32_t force_key,
    int64_t *output_type_out,
    int64_t *out_pts_out,
    int64_t *submit_ns_out,
    int64_t *query_ns_out,
    uint32_t *tries_out,
    size_t *coded_len_out,
    int32_t *status_out,
    uint8_t *err_buf,
    size_t err_len
) {
    (void)handle;
    (void)d3d11_texture;
    (void)pts;
    (void)force_key;
    if (output_type_out) *output_type_out = -1;
    if (out_pts_out) *out_pts_out = 0;
    if (submit_ns_out) *submit_ns_out = 0;
    if (query_ns_out) *query_ns_out = 0;
    if (tries_out) *tries_out = 0;
    if (coded_len_out) *coded_len_out = 0;
    if (status_out) *status_out = 0;
    write_unsupported(err_buf, err_len);
    return PLANCK_AMF_ERR_UNSUPPORTED_PLATFORM;
}

int32_t planck_amf_copy_output(
    uint64_t handle,
    uint8_t *dst,
    size_t dst_len
) {
    (void)handle;
    (void)dst;
    (void)dst_len;
    return PLANCK_AMF_ERR_UNSUPPORTED_PLATFORM;
}

int32_t planck_amf_set_bitrate(
    uint64_t handle,
    uint32_t bitrate_kbps,
    uint32_t fps,
    int32_t *status_out,
    uint8_t *err_buf,
    size_t err_len
) {
    (void)handle;
    (void)bitrate_kbps;
    (void)fps;
    if (status_out) *status_out = 0;
    write_unsupported(err_buf, err_len);
    return PLANCK_AMF_ERR_UNSUPPORTED_PLATFORM;
}

void planck_amf_close(uint64_t handle) {
    (void)handle;
}

int32_t planck_amf_pause_opening(void) {
    return 1;
}

void planck_amf_resume_opening(void) {
}
