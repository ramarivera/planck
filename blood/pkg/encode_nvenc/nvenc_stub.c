// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

// macOS has no NVENC. Every call reports that.

#include "nvenc_abi.h"
#include "nvenc_no_cuda.h"
#include "nvenc_no_d3d11.h"

int32_t planck_nvenc_poll(uint64_t handle, uint64_t *meta, size_t meta_len, uint8_t *err_buf, size_t err_cap) {
    (void)handle; (void)meta; (void)meta_len;
    write_err(err_buf, err_cap, "nvenc: unavailable on this platform");
    return SHIM_NOT_AVAILABLE;
}

int32_t planck_nvenc_read(
    uint64_t handle, uint64_t offset, uint8_t *dst, size_t dst_len, uint32_t *offsets, size_t offsets_len
) {
    (void)handle; (void)offset; (void)dst; (void)dst_len; (void)offsets; (void)offsets_len;
    return SHIM_NOT_AVAILABLE;
}

void planck_nvenc_release(uint64_t handle, uint32_t last) { (void)handle; (void)last; }

int32_t planck_nvenc_set_bitrate(uint64_t handle, uint32_t kbps, uint8_t *err_buf, size_t err_cap) {
    (void)handle; (void)kbps;
    write_err(err_buf, err_cap, "nvenc: unavailable on this platform");
    return SHIM_NOT_AVAILABLE;
}

int32_t planck_nvenc_invalidate_refs(uint64_t handle, int64_t pts, uint8_t *err_buf, size_t err_cap) {
    (void)handle; (void)pts;
    write_err(err_buf, err_cap, "nvenc: unavailable on this platform");
    return SHIM_NOT_AVAILABLE;
}

void planck_nvenc_close(uint64_t handle) { (void)handle; }
