// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0
//
// Portable C11 non-Windows stub for `planck.decode_d3d11`.
// Returns structured `PLANCK_D3D11_DEC_ERR_UNSUPPORTED_PLATFORM` (-100) on Linux/macOS.

#include <stddef.h>
#include <stdint.h>
#include <string.h>

enum {
    PLANCK_D3D11_DEC_ERR_UNSUPPORTED_PLATFORM = -100,
};

static void write_unsupported(uint8_t *err_buf, size_t err_len) {
    static const char msg[] = "d3d11: Media Foundation D3D11 decoding requires Windows (mfplat.dll + d3d11.dll)";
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

int32_t planck_d3d11_dec_is_windows(void) {
    return 0;
}

int32_t planck_d3d11_dec_list_decoders(
    uint32_t codec_fourcc,
    uint8_t *names_buf,
    size_t names_cap,
    size_t *names_len_out,
    uint32_t *count_out,
    uint32_t *hr_out,
    uint8_t *err_buf,
    size_t err_len
) {
    (void)codec_fourcc;
    (void)names_buf;
    (void)names_cap;
    if (names_len_out) *names_len_out = 0;
    if (count_out) *count_out = 0;
    if (hr_out) *hr_out = 0;
    write_unsupported(err_buf, err_len);
    return PLANCK_D3D11_DEC_ERR_UNSUPPORTED_PLATFORM;
}

int32_t planck_d3d11_dec_open(
    uint64_t d3d11_device,
    uint32_t codec_fourcc,
    uint32_t hint_width,
    uint32_t hint_height,
    uint32_t fps,
    uint32_t max_wait_ms,
    uint64_t *handle_out,
    uint8_t *name_buf,
    size_t name_cap,
    uint32_t *out_format_out,
    uint32_t *out_width_out,
    uint32_t *out_height_out,
    uint32_t *hr_out,
    uint8_t *err_buf,
    size_t err_len
) {
    (void)d3d11_device;
    (void)codec_fourcc;
    (void)hint_width;
    (void)hint_height;
    (void)fps;
    (void)max_wait_ms;
    if (handle_out) *handle_out = 0;
    if (name_buf && name_cap > 0) name_buf[0] = 0;
    if (out_format_out) *out_format_out = 0;
    if (out_width_out) *out_width_out = 0;
    if (out_height_out) *out_height_out = 0;
    if (hr_out) *hr_out = 0;
    write_unsupported(err_buf, err_len);
    return PLANCK_D3D11_DEC_ERR_UNSUPPORTED_PLATFORM;
}

int32_t planck_d3d11_dec_decode(
    uint64_t handle,
    const uint8_t *au,
    size_t au_len,
    int64_t pts,
    uint64_t *texture_out,
    uint32_t *slice_out,
    uint64_t *sample_ref_out,
    uint32_t *format_out,
    uint32_t *width_out,
    uint32_t *height_out,
    int64_t *pts_out,
    uint64_t *latency_ns_out,
    uint32_t *dropped_delta_out,
    uint32_t *hr_out,
    uint8_t *err_buf,
    size_t err_len
) {
    (void)handle;
    (void)au;
    (void)au_len;
    (void)pts;
    if (texture_out) *texture_out = 0;
    if (slice_out) *slice_out = 0;
    if (sample_ref_out) *sample_ref_out = 0;
    if (format_out) *format_out = 0;
    if (width_out) *width_out = 0;
    if (height_out) *height_out = 0;
    if (pts_out) *pts_out = 0;
    if (latency_ns_out) *latency_ns_out = 0;
    if (dropped_delta_out) *dropped_delta_out = 0;
    if (hr_out) *hr_out = 0;
    write_unsupported(err_buf, err_len);
    return PLANCK_D3D11_DEC_ERR_UNSUPPORTED_PLATFORM;
}

void planck_d3d11_dec_release_sample(uint64_t sample_ref) {
    (void)sample_ref;
}

void planck_d3d11_dec_close(uint64_t handle) {
    (void)handle;
}

int32_t planck_d3d11_dec_copy_rgba(uint64_t handle, uint32_t slice, uint32_t w,
                                  uint32_t h, uint8_t *out, size_t cap) {
    (void)handle; (void)slice; (void)w; (void)h; (void)out; (void)cap;
    return -1;
}

int32_t planck_d3d11_dec_convert_rgba(uint64_t *cache, uint64_t texture, uint32_t slice,
                                     uint32_t w, uint32_t h, uint8_t *dst, size_t cap) {
    (void)cache; (void)texture; (void)slice; (void)w; (void)h; (void)dst; (void)cap;
    return -1;
}

void planck_d3d11_dec_free_converter(uint64_t handle) {
    (void)handle;
}

int32_t planck_d3d11_dec_ten_bit(uint64_t device, uint32_t codec_fourcc) {
    (void)device; (void)codec_fourcc;
    return 0;
}

// Declared in pyro_dec_win.c.
int32_t planck_d3d11_dec_pyro_open(
    uint64_t device, uint32_t width, uint32_t height, uint32_t ten_bit, const uint8_t *bands, size_t bands_len,
    const uint32_t *sizes, size_t sizes_len, uint64_t *handle, uint32_t *hr_out
) {
    (void)device; (void)width; (void)height; (void)ten_bit; (void)bands; (void)bands_len; (void)sizes; (void)sizes_len;
    *handle = 0;
    *hr_out = 0;
    return -100;
}

int32_t planck_d3d11_dec_pyro_shader(uint64_t handle, uint32_t which, const uint8_t *code, size_t code_len, uint32_t *hr_out) {
    (void)handle; (void)which; (void)code; (void)code_len;
    *hr_out = 0;
    return -100;
}

int32_t planck_d3d11_dec_pyro_decode(
    uint64_t handle, const uint8_t *data, size_t data_len, const uint8_t *recs, size_t recs_len,
    const uint8_t *params, size_t params_len, uint32_t coded, const uint32_t *passes, size_t passes_len,
    uint64_t *texture
) {
    (void)handle; (void)data; (void)data_len; (void)recs; (void)recs_len; (void)params; (void)params_len;
    (void)coded; (void)passes; (void)passes_len;
    *texture = 0;
    return -100;
}

int32_t planck_d3d11_dec_pyro_wait(uint64_t handle) { (void)handle; return -100; }

int32_t planck_d3d11_dec_pyro_read(uint64_t handle, uint64_t texture, uint8_t *out, size_t cap, uint32_t *hr_out) {
    (void)handle; (void)texture; (void)out; (void)cap;
    *hr_out = 0;
    return -100;
}

void planck_d3d11_dec_pyro_close(uint64_t handle) { (void)handle; }
