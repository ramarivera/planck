// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

// Portable non-Linux stub for `planck.decode_nvdec`.

#include <stddef.h>
#include <stdint.h>
#include <string.h>

static void nvdec_set_err(uint8_t *buf, size_t cap, const char *msg) {
    if (!buf || cap == 0) return;
    size_t n = strlen(msg);
    if (n >= cap) n = cap - 1u;
    memcpy(buf, msg, n);
    buf[n] = 0;
}

int32_t planck_nvdec_available(uint32_t *out_dev_count, uint8_t *err_buf, size_t err_cap) {
    if (out_dev_count) *out_dev_count = 0u;
    nvdec_set_err(err_buf, err_cap, "nvdec Linux backend unavailable on this platform");
    return -2;
}

uint64_t planck_nvdec_open(uint32_t codec, uint8_t *err_buf, size_t err_cap) {
    (void)codec;
    nvdec_set_err(err_buf, err_cap, "nvdec Linux backend unavailable on this platform");
    return 0u;
}

int32_t planck_nvdec_decode(
    uint64_t handle,
    const uint8_t *au, size_t au_len,
    int64_t pts,
    uint64_t *out_frame_meta, size_t out_frame_meta_len,
    uint8_t *err_buf, size_t err_cap
) {
    (void)handle; (void)au; (void)au_len; (void)pts; (void)out_frame_meta; (void)out_frame_meta_len;
    nvdec_set_err(err_buf, err_cap, "nvdec Linux backend unavailable on this platform");
    return -2;
}

int32_t planck_nvdec_export_dmabuf(
    uint64_t handle, uint32_t pool_idx, uint32_t slot,
    uint32_t *out_fourcc, uint64_t *out_modifier, uint32_t *out_planes,
    int32_t *out_fds, size_t out_fds_len,
    uint32_t *out_offsets, size_t out_offsets_len,
    uint32_t *out_pitches, size_t out_pitches_len,
    uint64_t *out_serial,
    uint8_t *err_buf, size_t err_cap
) {
    (void)handle; (void)pool_idx; (void)slot; (void)out_fds; (void)out_fds_len;
    (void)out_offsets; (void)out_offsets_len; (void)out_pitches; (void)out_pitches_len;
    if (out_fourcc) *out_fourcc = 0u;
    if (out_modifier) *out_modifier = 0u;
    if (out_planes) *out_planes = 0u;
    if (out_serial) *out_serial = 0u;
    nvdec_set_err(err_buf, err_cap, "nvdec Linux backend unavailable on this platform");
    return -2;
}

int32_t planck_nvdec_readback_yuv(
    uint64_t handle, uint32_t pool_idx, uint32_t slot, uint32_t vis_w, uint32_t vis_h,
    uint8_t *dst, size_t dst_len,
    uint8_t *err_buf, size_t err_cap
) {
    (void)handle; (void)pool_idx; (void)slot; (void)vis_w; (void)vis_h; (void)dst; (void)dst_len;
    nvdec_set_err(err_buf, err_cap, "nvdec Linux backend unavailable on this platform");
    return -2;
}

int32_t planck_nvdec_readback_bgra(
    uint64_t handle, uint32_t pool_idx, uint32_t slot, uint32_t vis_w, uint32_t vis_h,
    uint8_t *dst, size_t dst_len,
    uint8_t *err_buf, size_t err_cap
) {
    (void)handle; (void)pool_idx; (void)slot; (void)vis_w; (void)vis_h; (void)dst; (void)dst_len;
    nvdec_set_err(err_buf, err_cap, "nvdec Linux backend unavailable on this platform");
    return -2;
}

int32_t planck_nvdec_release(uint64_t handle, uint32_t pool_idx, uint32_t slot) {
    (void)handle; (void)pool_idx; (void)slot;
    return -2;
}

void planck_nvdec_close(uint64_t handle) {
    (void)handle;
}

uint32_t planck_nvdec_caps(void) { return 0u; }

int32_t planck_nvdec_convert_rgb(
    uint64_t handle, uint32_t pool_idx, uint32_t slot, uint32_t target,
    int32_t *out_fd, uint32_t *out_pitch, uint64_t *out_serial, uint8_t *err_buf, size_t err_cap
) {
    (void)handle; (void)pool_idx; (void)slot; (void)target; (void)out_fd; (void)out_pitch; (void)out_serial;
    nvdec_set_err(err_buf, err_cap, "nvdec Linux backend unavailable on this platform");
    return -2;
}
