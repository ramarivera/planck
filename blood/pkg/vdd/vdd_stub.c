// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

// Portable C11 non-Windows stub implementing `vdd_shim.h`.

#include "vdd_shim.h"

int32_t planck_vdd_is_windows(void) {
    return 0;
}

int32_t planck_vdd_device_path(
    uint8_t *path_out,
    size_t path_cap,
    size_t *path_len_out,
    uint32_t *winerr_out
) {
    (void)path_out;
    (void)path_cap;
    if (path_len_out) {
        *path_len_out = 0;
    }
    if (winerr_out) {
        *winerr_out = 0;
    }
    return PLANCK_VDD_ERR_UNSUPPORTED;
}

int32_t planck_vdd_open_device(
    uint64_t *handle_out,
    uint8_t *path_out,
    size_t path_cap,
    size_t *path_len_out,
    uint32_t *winerr_out
) {
    (void)path_out;
    (void)path_cap;
    if (handle_out) {
        *handle_out = 0;
    }
    if (path_len_out) {
        *path_len_out = 0;
    }
    if (winerr_out) {
        *winerr_out = 0;
    }
    return PLANCK_VDD_ERR_UNSUPPORTED;
}

int32_t planck_vdd_close_device(uint64_t handle) {
    (void)handle;
    return PLANCK_VDD_OK;
}

int32_t planck_vdd_get_protocol(
    uint64_t handle,
    uint8_t *major_out,
    uint8_t *minor_out,
    uint8_t *inc_out,
    uint8_t *test_out,
    uint32_t *winerr_out
) {
    (void)handle;
    if (major_out) {
        *major_out = 0;
    }
    if (minor_out) {
        *minor_out = 0;
    }
    if (inc_out) {
        *inc_out = 0;
    }
    if (test_out) {
        *test_out = 0;
    }
    if (winerr_out) {
        *winerr_out = 0;
    }
    return PLANCK_VDD_ERR_UNSUPPORTED;
}

int32_t planck_vdd_get_watchdog(
    uint64_t handle,
    uint32_t *timeout_sec_out,
    uint32_t *countdown_sec_out,
    uint32_t *winerr_out
) {
    (void)handle;
    if (timeout_sec_out) {
        *timeout_sec_out = 0;
    }
    if (countdown_sec_out) {
        *countdown_sec_out = 0;
    }
    if (winerr_out) {
        *winerr_out = 0;
    }
    return PLANCK_VDD_ERR_UNSUPPORTED;
}

int32_t planck_vdd_ping(uint64_t handle, uint32_t *winerr_out) {
    (void)handle;
    if (winerr_out) {
        *winerr_out = 0;
    }
    return PLANCK_VDD_ERR_UNSUPPORTED;
}

int32_t planck_vdd_watch_start(uint64_t device, uint32_t interval_ms, uint32_t limit,
                                uint64_t *watch_out, uint32_t *winerr_out) {
    (void)device;
    (void)interval_ms;
    (void)limit;
    if (watch_out) *watch_out = 0;
    if (winerr_out) *winerr_out = 0;
    return PLANCK_VDD_ERR_UNSUPPORTED;
}

uint32_t planck_vdd_watch_error(uint64_t token) { (void)token; return 0; }
void planck_vdd_watch_stop(uint64_t token) { (void)token; }

int32_t planck_vdd_set_render_adapter(uint64_t handle, uint64_t luid, uint32_t *winerr_out) {
    (void)handle;
    (void)luid;
    if (winerr_out) {
        *winerr_out = 0;
    }
    return PLANCK_VDD_ERR_UNSUPPORTED;
}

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
) {
    (void)handle;
    (void)width;
    (void)height;
    (void)refresh_mhz;
    (void)guid16;
    (void)guid_len;
    (void)name;
    (void)name_len;
    (void)serial;
    (void)serial_len;
    if (idd_luid_out) {
        *idd_luid_out = 0;
    }
    if (target_id_out) {
        *target_id_out = 0;
    }
    if (winerr_out) {
        *winerr_out = 0;
    }
    return PLANCK_VDD_ERR_UNSUPPORTED;
}

int32_t planck_vdd_remove(
    uint64_t handle,
    const uint8_t *guid16,
    size_t guid_len,
    uint32_t *winerr_out
) {
    (void)handle;
    (void)guid16;
    (void)guid_len;
    if (winerr_out) {
        *winerr_out = 0;
    }
    return PLANCK_VDD_ERR_UNSUPPORTED;
}

int32_t planck_vdd_read_registry(
    uint8_t *gpu_name_out,
    size_t gpu_name_cap,
    size_t *gpu_name_len_out,
    uint32_t *max_monitors_out
) {
    (void)gpu_name_out;
    (void)gpu_name_cap;
    if (gpu_name_len_out) {
        *gpu_name_len_out = 0;
    }
    if (max_monitors_out) {
        *max_monitors_out = 10;
    }
    return PLANCK_VDD_ERR_UNSUPPORTED;
}

int32_t planck_vdd_query_active(
    uint8_t *paths_out,
    size_t paths_cap,
    size_t *paths_len_out,
    uint8_t *modes_out,
    size_t modes_cap,
    size_t *modes_len_out,
    uint32_t *winerr_out
) {
    (void)paths_out;
    (void)paths_cap;
    (void)modes_out;
    (void)modes_cap;
    if (paths_len_out) {
        *paths_len_out = 0;
    }
    if (modes_len_out) {
        *modes_len_out = 0;
    }
    if (winerr_out) {
        *winerr_out = 0;
    }
    return PLANCK_VDD_ERR_UNSUPPORTED;
}

int32_t planck_vdd_set_display_config(
    const uint8_t *paths_bytes,
    size_t paths_len,
    const uint8_t *modes_bytes,
    size_t modes_len,
    uint32_t flags,
    uint32_t *winerr_out
) {
    (void)paths_bytes;
    (void)paths_len;
    (void)modes_bytes;
    (void)modes_len;
    (void)flags;
    if (winerr_out) {
        *winerr_out = 0;
    }
    return PLANCK_VDD_ERR_UNSUPPORTED;
}

int32_t planck_vdd_get_source_gdi_name(
    uint64_t adapter_luid,
    uint32_t source_id,
    uint8_t *name_out,
    size_t name_cap,
    size_t *name_len_out,
    uint32_t *winerr_out
) {
    (void)adapter_luid;
    (void)source_id;
    (void)name_out;
    (void)name_cap;
    if (name_len_out) {
        *name_len_out = 0;
    }
    if (winerr_out) {
        *winerr_out = 0;
    }
    return PLANCK_VDD_ERR_UNSUPPORTED;
}

int32_t planck_vdd_get_target_friendly_name(
    uint64_t adapter_luid,
    uint32_t target_id,
    uint8_t *name_out,
    size_t name_cap,
    size_t *name_len_out,
    uint32_t *winerr_out
) {
    (void)adapter_luid;
    (void)target_id;
    (void)name_out;
    (void)name_cap;
    if (name_len_out) {
        *name_len_out = 0;
    }
    if (winerr_out) {
        *winerr_out = 0;
    }
    return PLANCK_VDD_ERR_UNSUPPORTED;
}

int32_t planck_vdd_get_adapter_device_path(
    uint64_t adapter_luid,
    uint8_t *path_out,
    size_t path_cap,
    size_t *path_len_out,
    uint32_t *winerr_out
) {
    (void)adapter_luid;
    (void)path_out;
    (void)path_cap;
    if (path_len_out) {
        *path_len_out = 0;
    }
    if (winerr_out) {
        *winerr_out = 0;
    }
    return PLANCK_VDD_ERR_UNSUPPORTED;
}

int32_t planck_vdd_get_hdr(
    uint64_t adapter_luid,
    uint32_t target_id,
    int32_t *supported_out,
    int32_t *enabled_out,
    uint32_t *winerr_out
) {
    (void)adapter_luid;
    (void)target_id;
    if (supported_out) {
        *supported_out = 0;
    }
    if (enabled_out) {
        *enabled_out = 0;
    }
    if (winerr_out) {
        *winerr_out = 0;
    }
    return PLANCK_VDD_ERR_UNSUPPORTED;
}

int32_t planck_vdd_set_hdr(
    uint64_t adapter_luid,
    uint32_t target_id,
    int32_t enable,
    uint32_t *winerr_out
) {
    (void)adapter_luid;
    (void)target_id;
    (void)enable;
    if (winerr_out) {
        *winerr_out = 0;
    }
    return PLANCK_VDD_ERR_UNSUPPORTED;
}

int32_t planck_vdd_get_dpi_scale(
    uint64_t adapter_luid,
    uint32_t source_id,
    int32_t *min_rel_out,
    int32_t *cur_rel_out,
    int32_t *max_rel_out,
    uint32_t *winerr_out
) {
    (void)adapter_luid;
    (void)source_id;
    if (min_rel_out) {
        *min_rel_out = 0;
    }
    if (cur_rel_out) {
        *cur_rel_out = 0;
    }
    if (max_rel_out) {
        *max_rel_out = 0;
    }
    if (winerr_out) {
        *winerr_out = 0;
    }
    return PLANCK_VDD_ERR_UNSUPPORTED;
}

int32_t planck_vdd_set_dpi_scale(
    uint64_t adapter_luid,
    uint32_t source_id,
    int32_t rel,
    uint32_t *winerr_out
) {
    (void)adapter_luid;
    (void)source_id;
    (void)rel;
    if (winerr_out) {
        *winerr_out = 0;
    }
    return PLANCK_VDD_ERR_UNSUPPORTED;
}

int32_t planck_vdd_set_gdi_mode(
    const uint8_t *gdi_name,
    size_t gdi_len,
    uint32_t width,
    uint32_t height,
    uint32_t refresh_mhz,
    uint32_t *winerr_out
) {
    (void)gdi_name;
    (void)gdi_len;
    (void)width;
    (void)height;
    (void)refresh_mhz;
    if (winerr_out) {
        *winerr_out = 0;
    }
    return PLANCK_VDD_ERR_UNSUPPORTED;
}
