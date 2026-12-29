// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

// Portable non-Linux stub for `planck.encode_vaapi`.

#include <stddef.h>
#include <stdint.h>
#include <string.h>

static void va_enc_set_err(uint8_t *buf, size_t cap, const char *msg) {
    if (!buf || cap == 0) return;
    size_t n = strlen(msg);
    if (n >= cap) n = cap - 1u;
    memcpy(buf, msg, n);
    buf[n] = 0;
}

int32_t planck_va_enc_probe(
    const uint8_t *path, size_t path_len,
    uint32_t *out_flags,
    uint8_t *vendor_buf, size_t vendor_cap,
    size_t *vendor_len
) {
    (void)path; (void)path_len; (void)vendor_buf; (void)vendor_cap;
    if (out_flags) *out_flags = 0u;
    if (vendor_len) *vendor_len = 0u;
    return -3;
}

uint64_t planck_va_enc_open(
    const uint8_t *path, size_t path_len,
    uint32_t codec, uint32_t ten_bit, uint32_t vis_w, uint32_t vis_h,
    uint32_t *out_info, size_t out_info_len,
    uint8_t *err_buf, size_t err_cap
) {
    (void)path; (void)path_len; (void)codec; (void)ten_bit; (void)vis_w; (void)vis_h;
    (void)out_info; (void)out_info_len;
    va_enc_set_err(err_buf, err_cap, "vaapi encoder is Linux-only");
    return 0u;
}

int32_t planck_va_enc_vendor(uint64_t handle, uint8_t *buf, size_t cap, size_t *out_len) {
    (void)handle; (void)buf; (void)cap;
    if (out_len) *out_len = 0u;
    return -3;
}

int32_t planck_va_enc_upload_bgra(
    uint64_t handle, uint32_t drm_fourcc,
    const uint8_t *data, size_t data_len,
    uint32_t stride, uint32_t w, uint32_t h,
    uint8_t *err_buf, size_t err_cap
) {
    (void)handle; (void)drm_fourcc; (void)data; (void)data_len;
    (void)stride; (void)w; (void)h;
    va_enc_set_err(err_buf, err_cap, "vaapi encoder is Linux-only");
    return -3;
}

int32_t planck_va_enc_upload_yuv(
    uint64_t handle, uint32_t ten_bit,
    const uint8_t *y_data, size_t y_len,
    const uint8_t *uv_data, size_t uv_len,
    uint32_t y_stride, uint32_t uv_stride, uint32_t w, uint32_t h,
    uint8_t *err_buf, size_t err_cap
) {
    (void)handle; (void)ten_bit; (void)y_data; (void)y_len; (void)uv_data; (void)uv_len;
    (void)y_stride; (void)uv_stride; (void)w; (void)h;
    va_enc_set_err(err_buf, err_cap, "vaapi encoder is Linux-only");
    return -3;
}

int32_t planck_va_enc_import_dmabuf(
    uint64_t handle, uint32_t drm_fourcc, uint64_t modifier,
    uint32_t w, uint32_t h, uint32_t num_planes,
    const int32_t *fds, size_t fds_len,
    const uint32_t *offsets, size_t offsets_len,
    const uint32_t *pitches, size_t pitches_len,
    uint64_t serial,
    uint8_t *err_buf, size_t err_cap
) {
    (void)handle; (void)drm_fourcc; (void)modifier; (void)w; (void)h; (void)num_planes;
    (void)fds; (void)fds_len; (void)offsets; (void)offsets_len; (void)pitches; (void)pitches_len;
    (void)serial;
    va_enc_set_err(err_buf, err_cap, "vaapi encoder is Linux-only");
    return -3;
}

int32_t planck_va_enc_submit_hevc(
    uint64_t handle,
    const uint32_t *params, size_t params_len,
    const uint32_t *slice_starts, size_t slice_starts_len,
    const uint8_t *packed_ps, size_t packed_ps_len,
    const uint8_t *packed_slices, size_t packed_slices_len,
    const uint32_t *packed_slice_offsets, size_t packed_slice_offsets_len,
    const uint32_t *packed_slice_lens, size_t packed_slice_lens_len,
    uint8_t *dst, size_t dst_len,
    size_t *out_len,
    uint8_t *err_buf, size_t err_cap
) {
    (void)dst; (void)dst_len;
    (void)handle; (void)params; (void)params_len; (void)slice_starts; (void)slice_starts_len;
    (void)packed_ps; (void)packed_ps_len; (void)packed_slices; (void)packed_slices_len;
    (void)packed_slice_offsets; (void)packed_slice_offsets_len;
    (void)packed_slice_lens; (void)packed_slice_lens_len;
    if (out_len) *out_len = 0u;
    va_enc_set_err(err_buf, err_cap, "vaapi encoder is Linux-only");
    return -3;
}

int32_t planck_va_enc_submit_h264(
    uint64_t handle,
    const uint32_t *params, size_t params_len,
    const uint32_t *slice_starts, size_t slice_starts_len,
    const uint8_t *packed_sps, size_t packed_sps_len,
    const uint8_t *packed_pps, size_t packed_pps_len,
    const uint8_t *packed_slices, size_t packed_slices_len,
    const uint32_t *packed_slice_offsets, size_t packed_slice_offsets_len,
    const uint32_t *packed_slice_byte_lens, size_t packed_slice_byte_lens_len,
    const uint32_t *packed_slice_bit_lens, size_t packed_slice_bit_lens_len,
    uint8_t *dst, size_t dst_len,
    size_t *out_len,
    uint8_t *err_buf, size_t err_cap
) {
    (void)dst; (void)dst_len;
    (void)handle; (void)params; (void)params_len; (void)slice_starts; (void)slice_starts_len;
    (void)packed_sps; (void)packed_sps_len; (void)packed_pps; (void)packed_pps_len;
    (void)packed_slices; (void)packed_slices_len;
    (void)packed_slice_offsets; (void)packed_slice_offsets_len;
    (void)packed_slice_byte_lens; (void)packed_slice_byte_lens_len;
    (void)packed_slice_bit_lens; (void)packed_slice_bit_lens_len;
    if (out_len) *out_len = 0u;
    va_enc_set_err(err_buf, err_cap, "vaapi encoder is Linux-only");
    return -3;
}

int32_t planck_va_enc_copy_coded(uint64_t handle, uint8_t *dst, size_t dst_len) {
    (void)handle; (void)dst; (void)dst_len;
    return -3;
}

void planck_va_enc_close(uint64_t handle) {
    (void)handle;
}
