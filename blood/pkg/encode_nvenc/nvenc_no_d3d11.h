// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

// The Windows-only half of the ABI, for the platforms without it.

int32_t planck_nvenc_d3d11_probe(uint64_t device, uint32_t *caps, size_t caps_len, uint8_t *err_buf, size_t err_cap) {
    (void)device; (void)caps; (void)caps_len;
    write_err(err_buf, err_cap, "nvenc: D3D11 input needs Windows");
    return SHIM_NOT_AVAILABLE;
}

int32_t planck_nvenc_d3d11_open(
    uint64_t device,
    const uint32_t *cfg, size_t cfg_len,
    uint32_t *out_caps, size_t out_caps_len,
    uint64_t *out_handle,
    uint8_t *err_buf, size_t err_cap
) {
    (void)device; (void)cfg; (void)cfg_len; (void)out_caps; (void)out_caps_len;
    *out_handle = 0;
    write_err(err_buf, err_cap, "nvenc: D3D11 input needs Windows");
    return SHIM_NOT_AVAILABLE;
}

int32_t planck_nvenc_submit_d3d11(
    uint64_t handle, uint64_t texture, uint32_t format,
    uint32_t w, uint32_t h, uint32_t force_key,
    uint8_t *err_buf, size_t err_cap
) {
    (void)handle; (void)texture; (void)format; (void)w; (void)h; (void)force_key;
    write_err(err_buf, err_cap, "nvenc: D3D11 input needs Windows");
    return SHIM_NOT_AVAILABLE;
}

int32_t planck_nvenc_power_acquire(uint64_t *out_guard, uint8_t *err_buf, size_t err_cap) {
    *out_guard = 0;
    write_err(err_buf, err_cap, "nvenc: the driver power policy needs Windows");
    return SHIM_NOT_AVAILABLE;
}

int32_t planck_nvenc_power_release(uint64_t guard, uint8_t *err_buf, size_t err_cap) {
    (void)guard; (void)err_buf; (void)err_cap;
    return SHIM_OK;
}

int32_t planck_nvenc_power_read(uint32_t *is_set, uint32_t *value, uint8_t *err_buf, size_t err_cap) {
    *is_set = 0;
    *value = 0;
    write_err(err_buf, err_cap, "nvenc: the driver power policy needs Windows");
    return SHIM_NOT_AVAILABLE;
}
