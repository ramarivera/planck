// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

// Narrow C11 ABI header for `planck.vdd`, implemented by `vdd_windows_shim.c`
// on Windows (`_WIN32`) and by `vdd_stub.c` on non-Windows hosts.

#ifndef PLANCK_VDD_SHIM_H
#define PLANCK_VDD_SHIM_H

#include <stddef.h>
#include <stdint.h>

enum {
    PLANCK_VDD_OK = 0,
    PLANCK_VDD_ERR_INVALID_ARG = -1,
    PLANCK_VDD_ERR_NOT_INSTALLED = -2,
    PLANCK_VDD_ERR_ACCESS_DENIED = -3,
    PLANCK_VDD_ERR_NOT_FOUND = -4,
    PLANCK_VDD_ERR_BUFFER_TOO_SMALL = -5,
    PLANCK_VDD_ERR_OS = -6,
    PLANCK_VDD_ERR_UNSUPPORTED = -100,
};

// Platform probe.
int32_t planck_vdd_is_windows(void);

// SudoVDA device discovery, lifecycle, and IOCTL protocol 0.2.1.
int32_t planck_vdd_device_path(
    uint8_t *path_out,
    size_t path_cap,
    size_t *path_len_out,
    uint32_t *winerr_out
);
int32_t planck_vdd_open_device(
    uint64_t *handle_out,
    uint8_t *path_out,
    size_t path_cap,
    size_t *path_len_out,
    uint32_t *winerr_out
);
int32_t planck_vdd_close_device(uint64_t handle);
int32_t planck_vdd_get_protocol(
    uint64_t handle,
    uint8_t *major_out,
    uint8_t *minor_out,
    uint8_t *inc_out,
    uint8_t *test_out,
    uint32_t *winerr_out
);
int32_t planck_vdd_get_watchdog(
    uint64_t handle,
    uint32_t *timeout_sec_out,
    uint32_t *countdown_sec_out,
    uint32_t *winerr_out
);
int32_t planck_vdd_ping(uint64_t handle, uint32_t *winerr_out);
int32_t planck_vdd_watch_start(uint64_t device, uint32_t interval_ms, uint32_t limit,
                                uint64_t *watch_out, uint32_t *winerr_out);
uint32_t planck_vdd_watch_error(uint64_t token);
void planck_vdd_watch_stop(uint64_t token);
int32_t planck_vdd_set_render_adapter(uint64_t handle, uint64_t luid, uint32_t *winerr_out);
int32_t planck_vdd_add(
    uint64_t handle,
    uint32_t width,
    uint32_t height,
    uint32_t refresh_mhz,
    const uint8_t *guid16,
    size_t guid_len,
    const uint8_t *name,
    size_t name_len,
    const uint8_t *serial,
    size_t serial_len,
    uint64_t *idd_luid_out,
    uint32_t *target_id_out,
    uint32_t *winerr_out
);
int32_t planck_vdd_remove(
    uint64_t handle,
    const uint8_t *guid16,
    size_t guid_len,
    uint32_t *winerr_out
);
int32_t planck_vdd_read_registry(
    uint8_t *gpu_name_out,
    size_t gpu_name_cap,
    size_t *gpu_name_len_out,
    uint32_t *max_monitors_out
);

// DisplayConfig and GDI mode/HDR/DPI scale/isolation operations.
int32_t planck_vdd_query_active(
    uint8_t *paths_out,
    size_t paths_cap,
    size_t *paths_len_out,
    uint8_t *modes_out,
    size_t modes_cap,
    size_t *modes_len_out,
    uint32_t *winerr_out
);
int32_t planck_vdd_set_display_config(
    const uint8_t *paths_bytes,
    size_t paths_len,
    const uint8_t *modes_bytes,
    size_t modes_len,
    uint32_t flags,
    uint32_t *winerr_out
);
int32_t planck_vdd_get_source_gdi_name(
    uint64_t adapter_luid,
    uint32_t source_id,
    uint8_t *name_out,
    size_t name_cap,
    size_t *name_len_out,
    uint32_t *winerr_out
);
int32_t planck_vdd_get_target_friendly_name(
    uint64_t adapter_luid,
    uint32_t target_id,
    uint8_t *name_out,
    size_t name_cap,
    size_t *name_len_out,
    uint32_t *winerr_out
);
int32_t planck_vdd_get_adapter_device_path(
    uint64_t adapter_luid,
    uint8_t *path_out,
    size_t path_cap,
    size_t *path_len_out,
    uint32_t *winerr_out
);
int32_t planck_vdd_get_hdr(
    uint64_t adapter_luid,
    uint32_t target_id,
    int32_t *supported_out,
    int32_t *enabled_out,
    uint32_t *winerr_out
);
int32_t planck_vdd_set_hdr(
    uint64_t adapter_luid,
    uint32_t target_id,
    int32_t enable,
    uint32_t *winerr_out
);
int32_t planck_vdd_get_dpi_scale(
    uint64_t adapter_luid,
    uint32_t source_id,
    int32_t *min_rel_out,
    int32_t *cur_rel_out,
    int32_t *max_rel_out,
    uint32_t *winerr_out
);
int32_t planck_vdd_set_dpi_scale(
    uint64_t adapter_luid,
    uint32_t source_id,
    int32_t rel,
    uint32_t *winerr_out
);
int32_t planck_vdd_set_gdi_mode(
    const uint8_t *gdi_name,
    size_t gdi_len,
    uint32_t width,
    uint32_t height,
    uint32_t refresh_mhz,
    uint32_t *winerr_out
);

#endif // PLANCK_VDD_SHIM_H
