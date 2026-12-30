// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

// The Linux-only half of the ABI, for the platforms without it.

int32_t planck_nvenc_available(
    uint32_t *out_major, uint32_t *out_minor, uint32_t *out_dev_count,
    uint8_t *err_buf, size_t err_cap
) {
    *out_major = 0;
    *out_minor = 0;
    *out_dev_count = 0;
    write_err(err_buf, err_cap, "nvenc: CUDA input needs Linux");
    return SHIM_NOT_AVAILABLE;
}

int32_t planck_nvenc_device_info(
    int32_t ordinal,
    uint8_t *name_buf, size_t name_cap, size_t *name_len,
    uint8_t *bus_buf, size_t bus_cap, size_t *bus_len,
    uint64_t *vram_out,
    uint8_t *err_buf, size_t err_cap
) {
    (void)ordinal; (void)name_buf; (void)name_cap; (void)bus_buf; (void)bus_cap;
    *name_len = 0;
    *bus_len = 0;
    *vram_out = 0;
    write_err(err_buf, err_cap, "nvenc: CUDA input needs Linux");
    return SHIM_NOT_AVAILABLE;
}

int32_t planck_nvenc_probe(int32_t ordinal, uint32_t *caps, size_t caps_len, uint8_t *err_buf, size_t err_cap) {
    (void)ordinal; (void)caps; (void)caps_len;
    write_err(err_buf, err_cap, "nvenc: CUDA input needs Linux");
    return SHIM_NOT_AVAILABLE;
}

int32_t planck_nvenc_open(
    int32_t ordinal,
    const uint32_t *cfg, size_t cfg_len,
    uint32_t *out_caps, size_t out_caps_len,
    uint64_t *out_handle,
    uint8_t *err_buf, size_t err_cap
) {
    (void)ordinal; (void)cfg; (void)cfg_len; (void)out_caps; (void)out_caps_len;
    *out_handle = 0;
    write_err(err_buf, err_cap, "nvenc: CUDA input needs Linux");
    return SHIM_NOT_AVAILABLE;
}

int32_t planck_nvenc_submit_host(
    uint64_t handle, uint32_t drm_fourcc,
    const uint8_t *plane0, size_t plane0_len, uint32_t pitch0,
    const uint8_t *plane1, size_t plane1_len, uint32_t pitch1,
    uint32_t w, uint32_t h, uint32_t force_key,
    uint8_t *err_buf, size_t err_cap
) {
    (void)handle; (void)drm_fourcc; (void)plane0; (void)plane0_len; (void)pitch0;
    (void)plane1; (void)plane1_len; (void)pitch1; (void)w; (void)h; (void)force_key;
    write_err(err_buf, err_cap, "nvenc: CUDA input needs Linux");
    return SHIM_NOT_AVAILABLE;
}

int32_t planck_nvenc_submit_pixels(
    uint64_t handle, uint32_t drm_fourcc, const uint8_t *pixels, size_t size, uint32_t pitch,
    uint32_t w, uint32_t h, uint32_t force_key,
    uint8_t *err_buf, size_t err_cap
) {
    (void)handle; (void)drm_fourcc; (void)pixels; (void)size; (void)pitch; (void)w; (void)h; (void)force_key;
    write_err(err_buf, err_cap, "nvenc: CUDA input needs Linux");
    return SHIM_NOT_AVAILABLE;
}

int32_t planck_nvenc_submit_dmabuf(
    uint64_t handle, uint32_t drm_fourcc, uint64_t modifier,
    uint32_t w, uint32_t h, uint32_t num_planes,
    const int32_t *fds, size_t fds_len,
    const uint32_t *offsets, size_t offsets_len,
    const uint32_t *pitches, size_t pitches_len,
    uint64_t serial, uint32_t force_key,
    uint8_t *err_buf, size_t err_cap
) {
    (void)handle; (void)drm_fourcc; (void)modifier; (void)w; (void)h; (void)num_planes;
    (void)fds; (void)fds_len; (void)offsets; (void)offsets_len; (void)pitches; (void)pitches_len;
    (void)serial; (void)force_key;
    write_err(err_buf, err_cap, "nvenc: CUDA input needs Linux");
    return SHIM_NOT_AVAILABLE;
}
