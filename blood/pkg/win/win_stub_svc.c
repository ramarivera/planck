// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

// win_svc_shim.h where there is no service control manager.

#include "win_svc_shim.h"

int32_t planck_win_svc_begin(const uint8_t *name, size_t name_len, uint32_t *winerr_out) {
    (void)name;
    (void)name_len;
    (void)winerr_out;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_svc_wait(uint64_t worker, uint32_t timeout_ms, uint32_t *winerr_out) {
    (void)worker;
    (void)timeout_ms;
    (void)winerr_out;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

void planck_win_svc_end(uint32_t exit_code) {
    (void)exit_code;
}

int32_t planck_win_svc_worker_start(
    uint32_t session, const uint8_t *exe, size_t exe_len, const uint8_t *cmdline, size_t cmdline_len,
    uint64_t *worker_out, int32_t *step_out, uint32_t *winerr_out
) {
    (void)session;
    (void)exe;
    (void)exe_len;
    (void)cmdline;
    (void)cmdline_len;
    (void)worker_out;
    (void)step_out;
    (void)winerr_out;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

void planck_win_svc_worker_stop(uint64_t worker, uint32_t grace_ms) {
    (void)worker;
    (void)grace_ms;
}

uint32_t planck_win_svc_worker_exit_code(uint64_t worker) {
    (void)worker;
    return 0;
}

void planck_win_svc_worker_close(uint64_t worker) {
    (void)worker;
}

int32_t planck_win_svc_config(
    const uint8_t *name, size_t name_len, int32_t *found_out, uint8_t *path_out, size_t path_cap,
    size_t *path_len_out, uint8_t *account_out, size_t account_cap, size_t *account_len_out,
    uint32_t *winerr_out
) {
    (void)name;
    (void)name_len;
    (void)found_out;
    (void)path_out;
    (void)path_cap;
    (void)path_len_out;
    (void)account_out;
    (void)account_cap;
    (void)account_len_out;
    (void)winerr_out;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_svc_status(const uint8_t *name, size_t name_len, uint32_t *state_out, uint32_t *winerr_out) {
    (void)name;
    (void)name_len;
    (void)state_out;
    (void)winerr_out;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_svc_create(
    const uint8_t *name, size_t name_len, const uint8_t *display, size_t display_len,
    const uint8_t *cmdline, size_t cmdline_len, uint32_t *winerr_out
) {
    (void)name;
    (void)name_len;
    (void)display;
    (void)display_len;
    (void)cmdline;
    (void)cmdline_len;
    (void)winerr_out;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_svc_set_recovery(const uint8_t *name, size_t name_len, uint32_t *winerr_out) {
    (void)name;
    (void)name_len;
    (void)winerr_out;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_svc_start(const uint8_t *name, size_t name_len, uint32_t *winerr_out) {
    (void)name;
    (void)name_len;
    (void)winerr_out;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_svc_request_stop(const uint8_t *name, size_t name_len, uint32_t *winerr_out) {
    (void)name;
    (void)name_len;
    (void)winerr_out;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_svc_delete(const uint8_t *name, size_t name_len, uint32_t *winerr_out) {
    (void)name;
    (void)name_len;
    (void)winerr_out;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_svc_split_command(
    const uint8_t *cmdline, size_t cmdline_len, uint8_t *out, size_t cap, size_t *len_out,
    uint32_t *winerr_out
) {
    (void)cmdline;
    (void)cmdline_len;
    (void)out;
    (void)cap;
    (void)len_out;
    (void)winerr_out;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_svc_folder(int32_t which, uint8_t *out, size_t cap, size_t *len_out, uint32_t *winerr_out) {
    (void)which;
    (void)out;
    (void)cap;
    (void)len_out;
    (void)winerr_out;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_svc_import_profile(
    const uint8_t *sid, size_t sid_len, uint8_t *out, size_t cap, size_t *len_out,
    uint32_t *winerr_out
) {
    (void)sid;
    (void)sid_len;
    (void)out;
    (void)cap;
    (void)len_out;
    (void)winerr_out;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_svc_registry(
    int32_t op, const uint8_t *key, size_t key_len, const uint8_t *value, size_t value_len,
    const uint8_t *data, size_t data_len, uint8_t *out, size_t cap, size_t *len_out,
    uint32_t *winerr_out
) {
    (void)op;
    (void)key;
    (void)key_len;
    (void)value;
    (void)value_len;
    (void)data;
    (void)data_len;
    (void)out;
    (void)cap;
    (void)len_out;
    (void)winerr_out;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_svc_run_quiet(
    const uint8_t *exe, size_t exe_len, const uint8_t *cmdline, size_t cmdline_len, uint8_t *out,
    size_t cap, size_t *len_out, uint32_t *exit_out, uint32_t *winerr_out
) {
    (void)exe;
    (void)exe_len;
    (void)cmdline;
    (void)cmdline_len;
    (void)out;
    (void)cap;
    (void)len_out;
    (void)exit_out;
    (void)winerr_out;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_svc_end_image(const uint8_t *path, size_t path_len, uint32_t *winerr_out) {
    (void)path;
    (void)path_len;
    (void)winerr_out;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_res_begin(const uint8_t *path, size_t path_len, uint64_t *update_out, uint32_t *winerr_out) {
    (void)path;
    (void)path_len;
    (void)update_out;
    (void)winerr_out;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_res_set(
    uint64_t update, uint32_t type, uint32_t id, uint32_t lang, const uint8_t *data, size_t len, uint32_t *winerr_out
) {
    (void)update;
    (void)type;
    (void)id;
    (void)lang;
    (void)data;
    (void)len;
    (void)winerr_out;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_win_res_end(uint64_t update, int32_t discard, uint32_t *winerr_out) {
    (void)update;
    (void)discard;
    (void)winerr_out;
    return PLANCK_WIN_ERR_UNSUPPORTED;
}
