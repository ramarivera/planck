// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

// Portable non-Linux stub for `planck.encode_nvenc`.

#include <stddef.h>
#include <stdint.h>
#include <string.h>

static void nvenc_set_err(uint8_t *buf, size_t cap, const char *msg) {
    if (!buf || cap == 0) return;
    size_t n = strlen(msg);
    if (n >= cap) n = cap - 1u;
    memcpy(buf, msg, n);
    buf[n] = 0;
}

int32_t planck_nvenc_available(
    uint32_t *out_major, uint32_t *out_minor, uint32_t *out_dev_count,
    uint8_t *err_buf, size_t err_cap
) {
    if (out_major) *out_major = 0u;
    if (out_minor) *out_minor = 0u;
    if (out_dev_count) *out_dev_count = 0u;
    nvenc_set_err(err_buf, err_cap, "nvenc Linux backend unavailable on this platform");
    return -2;
}

int32_t planck_nvenc_device_info(
    int32_t ordinal,
    uint8_t *name_buf, size_t name_cap, size_t *name_len,
    uint8_t *bus_buf, size_t bus_cap, size_t *bus_len,
    uint64_t *vram_out,
    uint8_t *err_buf, size_t err_cap
) {
    (void)ordinal; (void)name_buf; (void)name_cap; (void)bus_buf; (void)bus_cap;
    if (name_len) *name_len = 0u;
    if (bus_len) *bus_len = 0u;
    if (vram_out) *vram_out = 0u;
    nvenc_set_err(err_buf, err_cap, "nvenc Linux backend unavailable on this platform");
    return -2;
}

int32_t planck_nvenc_probe(
    int32_t ordinal,
    uint32_t *out_caps, size_t out_caps_len,
    uint8_t *err_buf, size_t err_cap
) {
    (void)ordinal; (void)out_caps; (void)out_caps_len;
    nvenc_set_err(err_buf, err_cap, "nvenc Linux backend unavailable on this platform");
    return -2;
}

uint64_t planck_nvenc_open(
    int32_t ordinal,
    const uint32_t *cfg_u32, size_t cfg_u32_len,
    uint32_t *out_caps, size_t out_caps_len,
    uint8_t *err_buf, size_t err_cap
) {
    (void)ordinal; (void)cfg_u32; (void)cfg_u32_len; (void)out_caps; (void)out_caps_len;
    nvenc_set_err(err_buf, err_cap, "nvenc Linux backend unavailable on this platform");
    return 0u;
}

int32_t planck_nvenc_encode_host(
    uint64_t handle, uint32_t drm_fourcc,
    const uint8_t *plane0, size_t plane0_len, uint32_t pitch0,
    const uint8_t *plane1, size_t plane1_len, uint32_t pitch1,
    uint32_t w, uint32_t h, uint32_t force_key,
    uint64_t *out_meta, size_t out_meta_len,
    uint8_t *err_buf, size_t err_cap
) {
    (void)handle; (void)drm_fourcc; (void)plane0; (void)plane0_len; (void)pitch0;
    (void)plane1; (void)plane1_len; (void)pitch1; (void)w; (void)h; (void)force_key;
    (void)out_meta; (void)out_meta_len;
    nvenc_set_err(err_buf, err_cap, "nvenc Linux backend unavailable on this platform");
    return -2;
}

int32_t planck_nvenc_encode_dmabuf(
    uint64_t handle, uint32_t drm_fourcc, uint64_t modifier,
    uint32_t w, uint32_t h, uint32_t num_planes,
    const int32_t *fds, size_t fds_len,
    const uint32_t *offsets, size_t offsets_len,
    const uint32_t *pitches, size_t pitches_len,
    uint64_t serial, uint32_t force_key,
    uint64_t *out_meta, size_t out_meta_len,
    uint8_t *err_buf, size_t err_cap
) {
    (void)handle; (void)drm_fourcc; (void)modifier; (void)w; (void)h; (void)num_planes;
    (void)fds; (void)fds_len; (void)offsets; (void)offsets_len; (void)pitches; (void)pitches_len;
    (void)serial; (void)force_key; (void)out_meta; (void)out_meta_len;
    nvenc_set_err(err_buf, err_cap, "nvenc Linux backend unavailable on this platform");
    return -2;
}

int32_t planck_nvenc_copy_coded(
    uint64_t handle,
    uint8_t *dst, size_t dst_len,
    uint32_t *out_slice_offsets, size_t out_slice_offsets_len,
    uint32_t *out_num_slices
) {
    (void)handle; (void)dst; (void)dst_len; (void)out_slice_offsets; (void)out_slice_offsets_len;
    if (out_num_slices) *out_num_slices = 0u;
    return -2;
}

int32_t planck_nvenc_set_bitrate(uint64_t handle, uint32_t kbps, uint8_t *err_buf, size_t err_cap) {
    (void)handle; (void)kbps;
    nvenc_set_err(err_buf, err_cap, "nvenc Linux backend unavailable on this platform");
    return -2;
}

int32_t planck_nvenc_invalidate_refs(uint64_t handle, int64_t pts, uint8_t *err_buf, size_t err_cap) {
    (void)handle; (void)pts;
    nvenc_set_err(err_buf, err_cap, "nvenc Linux backend unavailable on this platform");
    return -2;
}

void planck_nvenc_close(uint64_t handle) {
    (void)handle;
}
