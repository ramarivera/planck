// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

// Service control manager, console-session worker and setup helpers for
// `planck.win.SvcNative`. Return codes are win_shim.h's.
#ifndef PLANCK_WIN_SVC_SHIM_H
#define PLANCK_WIN_SVC_SHIM_H

#include "win_shim.h"

// The running service. begin connects this process to the service control
// manager and returns once the service reports Running.
int32_t planck_win_svc_begin(const uint8_t *name, size_t name_len, uint32_t *winerr_out);
// 0 timeout, 1 stop requested, 2 console session changed, 3 worker exited.
int32_t planck_win_svc_wait(uint64_t worker, uint32_t timeout_ms, uint32_t *winerr_out);
// Reports an orderly stop for 0. After any other code the caller must end the
// process, which Windows then takes for a crash and recovers from.
void planck_win_svc_end(uint32_t exit_code);

// step_out names the call that failed (see worker_step in winsvc_run.blood).
int32_t planck_win_svc_worker_start(
    uint32_t session,
    const uint8_t *exe, size_t exe_len,
    const uint8_t *cmdline, size_t cmdline_len,
    uint64_t *worker_out, int32_t *step_out, uint32_t *winerr_out
);
void planck_win_svc_worker_stop(uint64_t worker, uint32_t grace_ms);
uint32_t planck_win_svc_worker_exit_code(uint64_t worker);
void planck_win_svc_worker_close(uint64_t worker);

// Setup: one service, by name.
int32_t planck_win_svc_config(
    const uint8_t *name, size_t name_len,
    int32_t *found_out,
    uint8_t *path_out, size_t path_cap, size_t *path_len_out,
    uint8_t *account_out, size_t account_cap, size_t *account_len_out,
    uint32_t *winerr_out
);
int32_t planck_win_svc_status(const uint8_t *name, size_t name_len, uint32_t *state_out, uint32_t *winerr_out);
int32_t planck_win_svc_create(
    const uint8_t *name, size_t name_len,
    const uint8_t *display, size_t display_len,
    const uint8_t *cmdline, size_t cmdline_len,
    uint32_t *winerr_out
);
int32_t planck_win_svc_set_recovery(const uint8_t *name, size_t name_len, uint32_t *winerr_out);
int32_t planck_win_svc_start(const uint8_t *name, size_t name_len, uint32_t *winerr_out);
int32_t planck_win_svc_request_stop(const uint8_t *name, size_t name_len, uint32_t *winerr_out);
int32_t planck_win_svc_delete(const uint8_t *name, size_t name_len, uint32_t *winerr_out);

// NUL-separated UTF-8 arguments, split as CommandLineToArgvW does.
int32_t planck_win_svc_split_command(
    const uint8_t *cmdline, size_t cmdline_len,
    uint8_t *out, size_t cap, size_t *len_out, uint32_t *winerr_out
);
// 0 Program Files, 1 the system directory, 2 this program itself.
int32_t planck_win_svc_folder(int32_t which, uint8_t *out, size_t cap, size_t *len_out, uint32_t *winerr_out);
// The roaming profile to import from, or nothing when it must not be read.
int32_t planck_win_svc_import_profile(
    const uint8_t *sid, size_t sid_len,
    uint8_t *out, size_t cap, size_t *len_out, uint32_t *winerr_out
);
// op: 0 get, 1 set, 2 delete. The key is under HKLM, 64-bit view.
int32_t planck_win_svc_registry(
    int32_t op,
    const uint8_t *key, size_t key_len,
    const uint8_t *value, size_t value_len,
    const uint8_t *data, size_t data_len,
    uint8_t *out, size_t cap, size_t *len_out, uint32_t *winerr_out
);
// Runs exe without a console window and collects stdout.
int32_t planck_win_svc_run_quiet(
    const uint8_t *exe, size_t exe_len,
    const uint8_t *cmdline, size_t cmdline_len,
    uint8_t *out, size_t cap, size_t *len_out,
    uint32_t *exit_out, uint32_t *winerr_out
);
// Resources of a finished exe, for the release build.
int32_t planck_win_res_begin(const uint8_t *path, size_t path_len, uint64_t *update_out, uint32_t *winerr_out);
int32_t planck_win_res_set(
    uint64_t update, uint32_t type, uint32_t id, uint32_t lang, const uint8_t *data, size_t len, uint32_t *winerr_out
);
int32_t planck_win_res_end(uint64_t update, int32_t discard, uint32_t *winerr_out);

// Ends every process whose image is exactly path.
int32_t planck_win_svc_end_image(const uint8_t *path, size_t path_len, uint32_t *winerr_out);

#endif
