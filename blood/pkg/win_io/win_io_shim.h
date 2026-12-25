/* Copyright 2026 Planck Contributors. Licensed under Apache-2.0. */
/* Shared C11 ABI header for `planck.win_io` Windows shims and portable stubs. */

#ifndef PLANCK_WIN_IO_SHIM_H
#define PLANCK_WIN_IO_SHIM_H

#include <stddef.h>
#include <stdint.h>

enum {
    PLANCK_WIN_OK = 0,
    PLANCK_WIN_ERR_INVALID = -1,
    PLANCK_WIN_ERR_NOMEM = -2,
    PLANCK_WIN_ERR_NOT_FOUND = -3,
    PLANCK_WIN_ERR_CLOSED = -4,
    PLANCK_WIN_ERR_BUSY = -5,
    PLANCK_WIN_ERR_TIMEOUT = -6,
    PLANCK_WIN_ERR_TOO_LARGE = -7,
    PLANCK_WIN_ERR_FORMAT = -8,
    PLANCK_WIN_ERR_NOT_CONN = -9,
    PLANCK_WIN_ERR_NO_ITEMS = -10,
    PLANCK_WIN_ERR_HRESULT = -11,
    PLANCK_WIN_ERR_WIN32 = -12,
    PLANCK_WIN_ERR_BACKEND = -13,
    PLANCK_WIN_ERR_UNSUPPORTED = -100,
};

enum {
    PLANCK_WIN_CAP_MODE_PROCESS_LOOPBACK = 1,
    PLANCK_WIN_CAP_MODE_ENDPOINT_LOOPBACK = 2,
    PLANCK_WIN_CAP_MODE_MICROPHONE = 3,
};

typedef struct planck_win_endpoint_state_t {
    uint32_t channels;
    uint32_t sample_rate;
    float level_db;
    uint32_t muted;
} planck_win_endpoint_state_t;

typedef struct planck_win_link_info_t {
    uint32_t if_index;
    uint32_t ipv6_if_index;
    uint32_t if_type;
    uint32_t mtu;
    uint64_t tx_link_speed_bps;
    uint64_t rx_link_speed_bps;
    uint32_t name_len;
    uint32_t pad0;
    uint8_t name[128];
} planck_win_link_info_t;

/* --- Platform / Clock --- */
int32_t planck_win_is_windows(void);
int32_t planck_win_qpc_now_ns(int64_t *ns_out);

/* --- Audio (WASAPI / Devices / Virtual Driver) --- */
int32_t planck_win_audio_list_devices(
    uint32_t is_input,
    uint8_t *out_ptr,
    size_t out_len,
    size_t *needed_out,
    uint8_t *err_ptr,
    size_t err_len);

int32_t planck_win_audio_running_apps(
    uint8_t *out_ptr,
    size_t out_len,
    size_t *needed_out,
    uint8_t *err_ptr,
    size_t err_len);

int32_t planck_win_audio_planck_driver_installed(
    uint32_t *installed_out,
    uint8_t *err_ptr,
    size_t err_len);

int32_t planck_win_audio_read_endpoint(
    const uint8_t *id_ptr,
    size_t id_len,
    planck_win_endpoint_state_t *state_out,
    uint32_t *hr_out,
    uint8_t *err_ptr,
    size_t err_len);

int32_t planck_win_audio_mute_default_output(
    uint8_t *id_out,
    size_t id_cap,
    size_t *id_len_out,
    uint32_t *was_muted_out,
    uint32_t *hr_out,
    uint8_t *err_ptr,
    size_t err_len);

int32_t planck_win_audio_set_mute(
    const uint8_t *id_ptr,
    size_t id_len,
    uint32_t mute,
    uint32_t *hr_out,
    uint8_t *err_ptr,
    size_t err_len);

void *planck_win_audio_capture_open(
    uint32_t is_mic,
    uint32_t endpoint_only,
    const uint8_t *id_ptr,
    size_t id_len,
    uint32_t *mode_out,
    uint32_t *channels_out,
    int32_t *err_code_out,
    uint32_t *hr_out,
    uint8_t *err_ptr,
    size_t err_len);

int32_t planck_win_audio_capture_read(
    void *ctx,
    int16_t *pcm_ptr,
    size_t pcm_len,
    int64_t *pts_ns_out,
    uint32_t timeout_ms,
    uint32_t *hr_out,
    uint8_t *err_ptr,
    size_t err_len);

void planck_win_audio_capture_stop(void *ctx);
void planck_win_audio_capture_close(void *ctx);

void *planck_win_audio_sink_open(
    const uint8_t *id_ptr,
    size_t id_len,
    uint32_t channels,
    uint32_t is_mic,
    float input_gain_db,
    uint32_t max_queue_ms,
    int32_t *err_code_out,
    uint32_t *hr_out,
    uint8_t *err_ptr,
    size_t err_len);

int32_t planck_win_audio_sink_write(
    void *ctx,
    const int16_t *pcm_ptr,
    size_t pcm_len,
    uint8_t *err_ptr,
    size_t err_len);

int32_t planck_win_audio_sink_stats(
    void *ctx,
    uint64_t *queued_samples_out,
    uint64_t *dropped_samples_out,
    uint32_t *stopped_out);

void planck_win_audio_sink_close(void *ctx);

/* --- Power, Desktop, DPI, LinkInfo, GPU DRS Power --- */
void *planck_win_power_keep_awake(
    uint32_t flags,
    int32_t *err_code_out,
    uint32_t *win32_err_out,
    uint8_t *err_ptr,
    size_t err_len);

void planck_win_power_release_awake(void *ctx);

int32_t planck_win_power_lock_screen(
    uint32_t *win32_err_out,
    uint8_t *err_ptr,
    size_t err_len);

int32_t planck_win_sync_thread_desktop(
    uint32_t *win32_err_out,
    uint8_t *err_ptr,
    size_t err_len);

int32_t planck_win_dpi_enter_per_monitor_v2(
    uint64_t *prev_ctx_out,
    uint32_t *win32_err_out,
    uint8_t *err_ptr,
    size_t err_len);

int32_t planck_win_dpi_restore(
    uint64_t prev_ctx,
    uint32_t *win32_err_out,
    uint8_t *err_ptr,
    size_t err_len);

int32_t planck_win_link_probe_index(
    uint32_t if_index,
    planck_win_link_info_t *info_out,
    uint32_t *win32_err_out,
    uint8_t *err_ptr,
    size_t err_len);

int32_t planck_win_link_list_adapters(
    planck_win_link_info_t *out_ptr,
    size_t out_len,
    size_t *count_out,
    uint32_t *win32_err_out,
    uint8_t *err_ptr,
    size_t err_len);

int32_t planck_win_link_route_for_addr(
    uint32_t is_v6,
    const uint8_t *addr_ptr,
    size_t addr_len,
    planck_win_link_info_t *info_out,
    uint32_t *win32_err_out,
    uint8_t *err_ptr,
    size_t err_len);

void *planck_win_gpu_drs_acquire(
    const uint8_t *exe_ptr,
    size_t exe_len,
    int32_t *err_code_out,
    int32_t *nv_status_out,
    uint8_t *err_ptr,
    size_t err_len);

int32_t planck_win_gpu_drs_release(
    void *ctx,
    int32_t *nv_status_out,
    uint8_t *err_ptr,
    size_t err_len);

int32_t planck_win_gpu_drs_read_pstate(
    const uint8_t *exe_ptr,
    size_t exe_len,
    uint32_t *value_out,
    uint32_t *is_set_out,
    int32_t *nv_status_out,
    uint8_t *err_ptr,
    size_t err_len);

#endif /* PLANCK_WIN_IO_SHIM_H */
