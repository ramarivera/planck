// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

// Portable C11 non-Darwin stub for `planck.capture_darwin`.

#include <stddef.h>
#include <stdint.h>

enum {
    PLANCK_SCK_ERR_UNSUPPORTED = -100,
};

int32_t planck_sck_is_darwin(void) {
    return 0;
}

int32_t planck_sck_allowed(void) {
    return 0;
}

int32_t planck_sck_main_display_id(uint32_t *id_out) {
    if (id_out) *id_out = 0;
    return PLANCK_SCK_ERR_UNSUPPORTED;
}

int32_t planck_sck_list_displays(
    uint8_t *out_buf,
    size_t out_cap,
    size_t *out_len,
    uint8_t *err_buf,
    size_t err_cap
) {
    (void)out_buf;
    (void)out_cap;
    if (out_len) *out_len = 0;
    if (err_buf && err_cap > 0) err_buf[0] = 0;
    return PLANCK_SCK_ERR_UNSUPPORTED;
}

int32_t planck_sck_open(
    uint32_t display_id,
    uint32_t width,
    uint32_t height,
    uint32_t fps,
    uint32_t pixel_format,
    uint32_t queue_depth,
    uint32_t flags,
    uint32_t audio_sample_rate,
    uint32_t audio_channels,
    uint64_t *handle_out,
    uint8_t *err_buf,
    size_t err_cap
) {
    (void)display_id;
    (void)width;
    (void)height;
    (void)fps;
    (void)pixel_format;
    (void)queue_depth;
    (void)flags;
    (void)audio_sample_rate;
    (void)audio_channels;
    if (handle_out) *handle_out = 0;
    if (err_buf && err_cap > 0) err_buf[0] = 0;
    return PLANCK_SCK_ERR_UNSUPPORTED;
}

int32_t planck_sck_reconfigure(
    uint64_t handle,
    uint32_t width,
    uint32_t height,
    uint32_t fps,
    uint32_t pixel_format,
    uint32_t queue_depth,
    uint32_t flags,
    uint32_t audio_sample_rate,
    uint32_t audio_channels,
    uint8_t *err_buf,
    size_t err_cap
) {
    (void)handle;
    (void)width;
    (void)height;
    (void)fps;
    (void)pixel_format;
    (void)queue_depth;
    (void)flags;
    (void)audio_sample_rate;
    (void)audio_channels;
    if (err_buf && err_cap > 0) err_buf[0] = 0;
    return PLANCK_SCK_ERR_UNSUPPORTED;
}

int32_t planck_sck_next_sample(
    uint64_t handle,
    uint32_t timeout_ms,
    uint64_t *pixel_buffer_out,
    uint64_t *io_surface_out,
    uint32_t *width_out,
    uint32_t *height_out,
    uint32_t *pixel_format_out,
    int64_t *display_time_ns_out,
    int64_t *delivered_ns_out,
    uint8_t *err_buf,
    size_t err_cap
) {
    (void)handle;
    (void)timeout_ms;
    if (pixel_buffer_out) *pixel_buffer_out = 0;
    if (io_surface_out) *io_surface_out = 0;
    if (width_out) *width_out = 0;
    if (height_out) *height_out = 0;
    if (pixel_format_out) *pixel_format_out = 0;
    if (display_time_ns_out) *display_time_ns_out = 0;
    if (delivered_ns_out) *delivered_ns_out = 0;
    if (err_buf && err_cap > 0) err_buf[0] = 0;
    return PLANCK_SCK_ERR_UNSUPPORTED;
}

int32_t planck_sck_poll_audio(
    uint64_t handle,
    float *pcm_out,
    size_t pcm_cap,
    uint32_t *frames_out,
    uint32_t *sample_rate_out,
    uint32_t *channels_out,
    int64_t *pts_ns_out
) {
    (void)handle;
    (void)pcm_out;
    (void)pcm_cap;
    if (frames_out) *frames_out = 0;
    if (sample_rate_out) *sample_rate_out = 0;
    if (channels_out) *channels_out = 0;
    if (pts_ns_out) *pts_ns_out = 0;
    return PLANCK_SCK_ERR_UNSUPPORTED;
}

void planck_sck_release_pixel_buffer(uint64_t pixel_buffer) {
    (void)pixel_buffer;
}

int32_t planck_sck_stats(uint64_t handle, uint64_t *out_counts, size_t out_len) {
    (void)handle;
    for (size_t i = 0; i < out_len; i++) {
        out_counts[i] = 0;
    }
    return PLANCK_SCK_ERR_UNSUPPORTED;
}

void planck_sck_close(uint64_t handle) {
    (void)handle;
}
