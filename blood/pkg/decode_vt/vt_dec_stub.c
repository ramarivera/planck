// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0
//
// Portable C11 non-Darwin stub for planck.decode_vt.
// Allows Linux and Windows builds, lints, and portable bitstream tests to run
// cleanly while returning structured UnsupportedPlatform errors for live
// VideoToolbox session calls.

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define PLANCK_VT_DEC_ERR_UNSUPPORTED_PLATFORM -100

static void write_unsupported(uint8_t *err_buf, size_t err_len) {
    static const char msg[] = "vt-dec: VideoToolbox decoding is only supported on macOS";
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

int32_t planck_vt_dec_is_darwin(void) {
    return 0;
}

int32_t planck_vt_dec_hardware_supported(uint32_t codec_fourcc) {
    (void)codec_fourcc;
    return 0;
}

int32_t planck_vt_dec_open(
    uint32_t codec_fourcc,
    uint32_t fps,
    uint64_t *out_handle,
    int32_t *out_status,
    uint8_t *err_buf,
    size_t err_len
) {
    (void)codec_fourcc;
    (void)fps;
    if (out_handle) {
        *out_handle = 0;
    }
    if (out_status) {
        *out_status = 0;
    }
    write_unsupported(err_buf, err_len);
    return PLANCK_VT_DEC_ERR_UNSUPPORTED_PLATFORM;
}

int32_t planck_vt_dec_set_h264_format(
    uint64_t handle,
    const uint8_t *packed_ps,
    size_t packed_ps_len,
    uint32_t nal_len_size,
    int32_t *out_status,
    uint8_t *err_buf,
    size_t err_len
) {
    (void)handle;
    (void)packed_ps;
    (void)packed_ps_len;
    (void)nal_len_size;
    if (out_status) {
        *out_status = 0;
    }
    write_unsupported(err_buf, err_len);
    return PLANCK_VT_DEC_ERR_UNSUPPORTED_PLATFORM;
}

int32_t planck_vt_dec_set_hevc_format(
    uint64_t handle,
    const uint8_t *packed_ps,
    size_t packed_ps_len,
    uint32_t ten_bit,
    uint32_t nal_len_size,
    int32_t *out_status,
    uint8_t *err_buf,
    size_t err_len
) {
    (void)handle;
    (void)packed_ps;
    (void)packed_ps_len;
    (void)ten_bit;
    (void)nal_len_size;
    if (out_status) {
        *out_status = 0;
    }
    write_unsupported(err_buf, err_len);
    return PLANCK_VT_DEC_ERR_UNSUPPORTED_PLATFORM;
}

int32_t planck_vt_dec_set_av1_format(
    uint64_t handle,
    uint32_t width,
    uint32_t height,
    uint32_t ten_bit,
    const uint8_t *av1c,
    size_t av1c_len,
    int32_t *out_status,
    uint8_t *err_buf,
    size_t err_len
) {
    (void)handle;
    (void)width;
    (void)height;
    (void)ten_bit;
    (void)av1c;
    (void)av1c_len;
    if (out_status) {
        *out_status = 0;
    }
    write_unsupported(err_buf, err_len);
    return PLANCK_VT_DEC_ERR_UNSUPPORTED_PLATFORM;
}

int32_t planck_vt_dec_decode_sample(
    uint64_t handle,
    const uint8_t *sample,
    size_t sample_len,
    int64_t pts,
    uint32_t timeout_ms,
    uint64_t *out_pixel_buffer,
    uint64_t *out_io_surface,
    uint32_t *out_width,
    uint32_t *out_height,
    uint32_t *out_pixel_format,
    int64_t *out_pts,
    int64_t *out_latency_ns,
    int32_t *out_status,
    uint8_t *err_buf,
    size_t err_len
) {
    (void)handle;
    (void)sample;
    (void)sample_len;
    (void)pts;
    (void)timeout_ms;
    if (out_pixel_buffer) {
        *out_pixel_buffer = 0;
    }
    if (out_io_surface) {
        *out_io_surface = 0;
    }
    if (out_width) {
        *out_width = 0;
    }
    if (out_height) {
        *out_height = 0;
    }
    if (out_pixel_format) {
        *out_pixel_format = 0;
    }
    if (out_pts) {
        *out_pts = 0;
    }
    if (out_latency_ns) {
        *out_latency_ns = 0;
    }
    if (out_status) {
        *out_status = 0;
    }
    write_unsupported(err_buf, err_len);
    return PLANCK_VT_DEC_ERR_UNSUPPORTED_PLATFORM;
}

int32_t planck_vt_dec_is_real_time(
    uint64_t handle,
    uint32_t *out_real_time,
    int32_t *out_status
) {
    (void)handle;
    if (out_real_time) {
        *out_real_time = 0;
    }
    if (out_status) {
        *out_status = 0;
    }
    return PLANCK_VT_DEC_ERR_UNSUPPORTED_PLATFORM;
}

int32_t planck_vt_dec_pixel_buffer_luma_copy(
    uint64_t pb_handle,
    uint8_t *dst,
    size_t dst_len,
    uint32_t *out_width,
    uint32_t *out_height,
    uint32_t *out_stride,
    uint32_t *out_pixel_format
) {
    (void)pb_handle;
    (void)dst;
    (void)dst_len;
    if (out_width) {
        *out_width = 0;
    }
    if (out_height) {
        *out_height = 0;
    }
    if (out_stride) {
        *out_stride = 0;
    }
    if (out_pixel_format) {
        *out_pixel_format = 0;
    }
    return PLANCK_VT_DEC_ERR_UNSUPPORTED_PLATFORM;
}

void planck_vt_dec_release_pixel_buffer(uint64_t pb_handle) {
    (void)pb_handle;
}

void planck_vt_dec_close(uint64_t handle) {
    (void)handle;
}

int32_t planck_vt_dec_copy_rgba(uint64_t handle, uint8_t *out, size_t cap) {
    (void)handle; (void)out; (void)cap;
    return PLANCK_VT_DEC_ERR_UNSUPPORTED_PLATFORM;
}
