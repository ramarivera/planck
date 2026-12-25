// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

// Portable C11 non-Darwin stub for `planck.encode_vt`.

#include <stddef.h>
#include <stdint.h>

enum {
    PLANCK_VT_ENC_ERR_UNSUPPORTED_PLATFORM = -100,
};

int32_t planck_vt_enc_is_darwin(void) {
    return 0;
}

int32_t planck_vt_enc_hw_decode_supported(uint32_t codec_fourcc) {
    (void)codec_fourcc;
    return 0;
}

int32_t planck_vt_enc_hw_encode_supported(uint32_t codec_fourcc) {
    (void)codec_fourcc;
    return 0;
}

int32_t planck_vt_enc_open(
    uint32_t codec_fourcc,
    uint32_t width,
    uint32_t height,
    uint32_t fps,
    uint32_t bitrate_kbps,
    uint32_t ten_bit,
    uint32_t hdr10,
    uint32_t want_low_latency,
    uint32_t *got_low_latency_out,
    uint64_t *handle_out,
    int32_t *status_out,
    uint8_t *err_buf,
    size_t err_cap
) {
    (void)codec_fourcc;
    (void)width;
    (void)height;
    (void)fps;
    (void)bitrate_kbps;
    (void)ten_bit;
    (void)hdr10;
    (void)want_low_latency;
    if (got_low_latency_out) *got_low_latency_out = 0;
    if (handle_out) *handle_out = 0;
    if (status_out) *status_out = 0;
    if (err_buf && err_cap > 0) err_buf[0] = 0;
    return PLANCK_VT_ENC_ERR_UNSUPPORTED_PLATFORM;
}

int32_t planck_vt_enc_set_bitrate(
    uint64_t handle,
    uint32_t bitrate_kbps,
    int32_t *status_out,
    uint8_t *err_buf,
    size_t err_cap
) {
    (void)handle;
    (void)bitrate_kbps;
    if (status_out) *status_out = 0;
    if (err_buf && err_cap > 0) err_buf[0] = 0;
    return PLANCK_VT_ENC_ERR_UNSUPPORTED_PLATFORM;
}

int32_t planck_vt_enc_encode_surface(
    uint64_t handle,
    uint64_t surface_handle,
    uint32_t is_iosurface,
    int64_t pts,
    uint32_t force_key,
    uint32_t *keyframe_out,
    int64_t *done_ns_out,
    size_t *payload_len_out,
    size_t *ps_len_out,
    int32_t *status_out,
    uint8_t *err_buf,
    size_t err_cap
) {
    (void)handle;
    (void)surface_handle;
    (void)is_iosurface;
    (void)pts;
    (void)force_key;
    if (keyframe_out) *keyframe_out = 0;
    if (done_ns_out) *done_ns_out = 0;
    if (payload_len_out) *payload_len_out = 0;
    if (ps_len_out) *ps_len_out = 0;
    if (status_out) *status_out = 0;
    if (err_buf && err_cap > 0) err_buf[0] = 0;
    return PLANCK_VT_ENC_ERR_UNSUPPORTED_PLATFORM;
}

int32_t planck_vt_enc_copy_output(
    uint64_t handle,
    uint8_t *ps_dst,
    size_t ps_cap,
    uint8_t *payload_dst,
    size_t payload_cap
) {
    (void)handle;
    (void)ps_dst;
    (void)ps_cap;
    (void)payload_dst;
    (void)payload_cap;
    return PLANCK_VT_ENC_ERR_UNSUPPORTED_PLATFORM;
}

void planck_vt_enc_close(uint64_t handle) {
    (void)handle;
}

int32_t planck_vt_enc_pixel_buffer_create(
    uint32_t width,
    uint32_t height,
    uint32_t pixel_format,
    uint64_t *pb_out,
    uint64_t *iosurface_out,
    int32_t *status_out
) {
    (void)width;
    (void)height;
    (void)pixel_format;
    if (pb_out) *pb_out = 0;
    if (iosurface_out) *iosurface_out = 0;
    if (status_out) *status_out = 0;
    return PLANCK_VT_ENC_ERR_UNSUPPORTED_PLATFORM;
}

int32_t planck_vt_enc_pixel_buffer_fill(
    uint64_t pixel_buffer,
    const uint8_t *plane0,
    size_t plane0_len,
    uint32_t row_bytes0,
    const uint8_t *plane1,
    size_t plane1_len,
    uint32_t row_bytes1,
    int32_t *status_out
) {
    (void)pixel_buffer;
    (void)plane0;
    (void)plane0_len;
    (void)row_bytes0;
    (void)plane1;
    (void)plane1_len;
    (void)row_bytes1;
    if (status_out) *status_out = 0;
    return PLANCK_VT_ENC_ERR_UNSUPPORTED_PLATFORM;
}

void planck_vt_enc_pixel_buffer_release(uint64_t pixel_buffer) {
    (void)pixel_buffer;
}
