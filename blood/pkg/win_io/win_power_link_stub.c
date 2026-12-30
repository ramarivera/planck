/* Copyright 2026 Planck Contributors. Licensed under Apache-2.0. */
/* Portable non-Windows C11 stubs for `planck.win_io` power, linkinfo, DPI, desktop & DRS. */

#include "win_io_shim.h"
#include <string.h>

static void win_pl_stub_set_unsup(uint8_t *err_ptr, size_t err_len, const char *op) {
    if (!err_ptr || err_len == 0) {
        return;
    }
    const char *prefix = "Windows Win32 API unavailable on this platform: ";
    size_t plen = strlen(prefix);
    size_t olen = op ? strlen(op) : 0;
    size_t pos = 0;
    for (size_t i = 0; i < plen && pos + 1 < err_len; i++) {
        err_ptr[pos++] = (uint8_t)prefix[i];
    }
    for (size_t i = 0; i < olen && pos + 1 < err_len; i++) {
        err_ptr[pos++] = (uint8_t)op[i];
    }
    err_ptr[pos] = 0;
}

int32_t planck_winio_is_windows(void) {
    return 0;
}

int32_t planck_winio_qpc_now_ns(int64_t *ns_out) {
    if (ns_out) {
        *ns_out = 0;
    }
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

void *planck_winio_power_keep_awake(
    uint32_t flags, int32_t *err_code_out, uint32_t *win32_err_out,
    uint8_t *err_ptr, size_t err_len) {
    (void)flags;
    if (err_code_out) {
        *err_code_out = PLANCK_WIN_ERR_UNSUPPORTED;
    }
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    win_pl_stub_set_unsup(err_ptr, err_len, "power_keep_awake");
    return NULL;
}

void planck_winio_power_release_awake(void *ctx) {
    (void)ctx;
}

int32_t planck_winio_less_motion(void) { return 0; }

int32_t planck_winio_power_lock_screen(
    uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    win_pl_stub_set_unsup(err_ptr, err_len, "power_lock_screen");
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_winio_sync_thread_desktop(
    uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    win_pl_stub_set_unsup(err_ptr, err_len, "sync_thread_desktop");
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_winio_dpi_enter_per_monitor_v2(
    uint64_t *prev_ctx_out, uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    if (prev_ctx_out) {
        *prev_ctx_out = 0;
    }
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    win_pl_stub_set_unsup(err_ptr, err_len, "dpi_enter_per_monitor_v2");
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_winio_dpi_restore(
    uint64_t prev_ctx, uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    (void)prev_ctx;
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    win_pl_stub_set_unsup(err_ptr, err_len, "dpi_restore");
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_winio_link_probe_index(
    uint32_t if_index, planck_winio_link_info_t *info_out,
    uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    (void)if_index;
    if (info_out) {
        memset(info_out, 0, sizeof(*info_out));
    }
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    win_pl_stub_set_unsup(err_ptr, err_len, "link_probe_index");
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_winio_link_list_adapters(
    planck_winio_link_info_t *out_ptr, size_t out_len, size_t *count_out,
    uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len) {
    (void)out_ptr;
    (void)out_len;
    if (count_out) {
        *count_out = 0;
    }
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    win_pl_stub_set_unsup(err_ptr, err_len, "link_list_adapters");
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_winio_link_route_for_addr(
    uint32_t is_v6, const uint8_t *addr_ptr, size_t addr_len,
    planck_winio_link_info_t *info_out, uint32_t *win32_err_out,
    uint8_t *err_ptr, size_t err_len) {
    (void)is_v6;
    (void)addr_ptr;
    (void)addr_len;
    if (info_out) {
        memset(info_out, 0, sizeof(*info_out));
    }
    if (win32_err_out) {
        *win32_err_out = 0;
    }
    win_pl_stub_set_unsup(err_ptr, err_len, "link_route_for_addr");
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

void *planck_winio_gpu_drs_acquire(
    const uint8_t *exe_ptr, size_t exe_len, int32_t *err_code_out,
    int32_t *nv_status_out, uint8_t *err_ptr, size_t err_len) {
    (void)exe_ptr;
    (void)exe_len;
    if (err_code_out) {
        *err_code_out = PLANCK_WIN_ERR_UNSUPPORTED;
    }
    if (nv_status_out) {
        *nv_status_out = 0;
    }
    win_pl_stub_set_unsup(err_ptr, err_len, "gpu_drs_acquire");
    return NULL;
}

int32_t planck_winio_gpu_drs_release(
    void *ctx, int32_t *nv_status_out, uint8_t *err_ptr, size_t err_len) {
    (void)ctx;
    if (nv_status_out) {
        *nv_status_out = 0;
    }
    win_pl_stub_set_unsup(err_ptr, err_len, "gpu_drs_release");
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_winio_gpu_drs_read_pstate(
    const uint8_t *exe_ptr, size_t exe_len, uint32_t *value_out,
    uint32_t *is_set_out, int32_t *nv_status_out, uint8_t *err_ptr, size_t err_len) {
    (void)exe_ptr;
    (void)exe_len;
    if (value_out) {
        *value_out = 0;
    }
    if (is_set_out) {
        *is_set_out = 0;
    }
    if (nv_status_out) {
        *nv_status_out = 0;
    }
    win_pl_stub_set_unsup(err_ptr, err_len, "gpu_drs_read_pstate");
    return PLANCK_WIN_ERR_UNSUPPORTED;
}
