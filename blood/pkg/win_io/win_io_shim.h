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

enum {
    PLANCK_WIN_CLIP_FMT_TEXT = 1,
    PLANCK_WIN_CLIP_FMT_PNG = 2,
    PLANCK_WIN_CLIP_FMT_DIB = 3,
};

typedef struct planck_winio_endpoint_state_t {
    uint32_t channels;
    uint32_t sample_rate;
    float level_db;
    uint32_t muted;
} planck_winio_endpoint_state_t;

typedef struct planck_winio_link_info_t {
    uint32_t if_index;
    uint32_t ipv6_if_index;
    uint32_t if_type;
    uint32_t mtu;
    uint64_t tx_link_speed_bps;
    uint64_t rx_link_speed_bps;
    uint32_t name_len;
    uint32_t pad0;
    uint8_t name[128];
} planck_winio_link_info_t;

typedef struct planck_winio_llhook_event_t {
    uint32_t vk;
    uint32_t scan;
    uint32_t flags;
    uint32_t chord;
    uint64_t extra_info;
    uint32_t alt_gr;
    uint32_t pad0;
} planck_winio_llhook_event_t;

typedef struct planck_winio_xinput_state_t {
    uint32_t packet;
    uint16_t buttons;
    uint8_t lt;
    uint8_t rt;
    int16_t lx;
    int16_t ly;
    int16_t rx;
    int16_t ry;
} planck_winio_xinput_state_t;

typedef struct planck_winio_xinput_info_t {
    uint32_t slot;
    uint8_t subtype;
    uint8_t battery_type;
    uint8_t battery_level;
    uint8_t connected;
} planck_winio_xinput_info_t;

typedef struct planck_winio_player_info_t {
    uint64_t d3d_device;
    uint32_t width;
    uint32_t height;
    uint32_t allow_tearing;
    uint32_t composite;
    uint32_t adapter_name_len;
    uint32_t pad0;
    uint8_t adapter_name[128];
} planck_winio_player_info_t;

/* --- Platform / Clock --- */
int32_t planck_winio_is_windows(void);
int32_t planck_winio_qpc_now_ns(int64_t *ns_out);

/* --- Audio (WASAPI / Devices / Virtual Driver) --- */
int32_t planck_winio_audio_list_devices(
    uint32_t is_input, uint8_t *out_ptr, size_t out_len, size_t *needed_out,
    uint8_t *err_ptr, size_t err_len);

int32_t planck_winio_audio_running_apps(
    uint8_t *out_ptr, size_t out_len, size_t *needed_out,
    uint8_t *err_ptr, size_t err_len);

int32_t planck_winio_audio_planck_driver_installed(
    uint32_t *installed_out, uint8_t *err_ptr, size_t err_len);

int32_t planck_winio_audio_read_endpoint(
    const uint8_t *id_ptr, size_t id_len, planck_winio_endpoint_state_t *state_out,
    uint32_t *hr_out, uint8_t *err_ptr, size_t err_len);

int32_t planck_winio_audio_mute_default_output(
    uint8_t *id_out, size_t id_cap, size_t *id_len_out, uint32_t *was_muted_out,
    uint32_t *hr_out, uint8_t *err_ptr, size_t err_len);

int32_t planck_winio_audio_set_mute(
    const uint8_t *id_ptr, size_t id_len, uint32_t mute,
    uint32_t *hr_out, uint8_t *err_ptr, size_t err_len);

void *planck_winio_audio_capture_open(
    uint32_t is_mic, uint32_t endpoint_only, const uint8_t *id_ptr, size_t id_len,
    uint32_t *mode_out, uint32_t *channels_out, int32_t *err_code_out,
    uint32_t *hr_out, uint8_t *err_ptr, size_t err_len);

int32_t planck_winio_audio_capture_read(
    void *ctx, int16_t *pcm_ptr, size_t pcm_len, int64_t *pts_ns_out,
    uint32_t timeout_ms, uint32_t *hr_out, uint8_t *err_ptr, size_t err_len);

void planck_winio_audio_capture_stop(void *ctx);
void planck_winio_audio_capture_close(void *ctx);

void *planck_winio_audio_sink_open(
    const uint8_t *id_ptr, size_t id_len, uint32_t channels, uint32_t is_mic,
    float input_gain_db, uint32_t max_queue_ms, int32_t *err_code_out,
    uint32_t *hr_out, uint8_t *err_ptr, size_t err_len);

int32_t planck_winio_audio_sink_write(
    void *ctx, const int16_t *pcm_ptr, size_t pcm_len,
    uint8_t *err_ptr, size_t err_len);

int32_t planck_winio_audio_sink_stats(
    void *ctx, uint64_t *queued_samples_out, uint64_t *dropped_samples_out,
    uint32_t *stopped_out);

void planck_winio_audio_sink_close(void *ctx);

/* --- Power, Desktop, DPI, LinkInfo, GPU DRS Power --- */
void *planck_winio_power_keep_awake(
    uint32_t flags, int32_t *err_code_out, uint32_t *win32_err_out,
    uint8_t *err_ptr, size_t err_len);

void planck_winio_power_release_awake(void *ctx);

int32_t planck_winio_less_motion(void);
int32_t planck_winio_power_lock_screen(
    uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len);

int32_t planck_winio_sync_thread_desktop(
    uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len);

int32_t planck_winio_dpi_enter_per_monitor_v2(
    uint64_t *prev_ctx_out, uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len);

int32_t planck_winio_dpi_restore(
    uint64_t prev_ctx, uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len);

int32_t planck_winio_link_probe_index(
    uint32_t if_index, planck_winio_link_info_t *info_out,
    uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len);

int32_t planck_winio_link_list_adapters(
    planck_winio_link_info_t *out_ptr, size_t out_len, size_t *count_out,
    uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len);

int32_t planck_winio_link_route_for_addr(
    uint32_t is_v6, const uint8_t *addr_ptr, size_t addr_len,
    planck_winio_link_info_t *info_out, uint32_t *win32_err_out,
    uint8_t *err_ptr, size_t err_len);

void *planck_winio_gpu_drs_acquire(
    const uint8_t *exe_ptr, size_t exe_len, int32_t *err_code_out,
    int32_t *nv_status_out, uint8_t *err_ptr, size_t err_len);

int32_t planck_winio_gpu_drs_release(
    void *ctx, int32_t *nv_status_out, uint8_t *err_ptr, size_t err_len);

int32_t planck_winio_gpu_drs_read_pstate(
    const uint8_t *exe_ptr, size_t exe_len, uint32_t *value_out,
    uint32_t *is_set_out, int32_t *nv_status_out, uint8_t *err_ptr, size_t err_len);

/* --- Input (SendInput, SendSAS, WH_KEYBOARD_LL Hook, Pointer Grab) --- */
int32_t planck_winio_window_key_down(uint16_t vk);

int32_t planck_winio_input_get_repeat_params(
    uint32_t *delay_val_out, uint32_t *speed_val_out,
    uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len);

int32_t planck_winio_input_send_key(
    uint16_t vk, uint16_t scan, uint32_t flags, uint64_t extra_info,
    uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len);

int32_t planck_winio_input_send_mouse(
    int32_t dx, int32_t dy, uint32_t mouse_data, uint32_t flags, uint64_t extra_info,
    uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len);

int32_t planck_winio_input_send_sas(
    uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len);

void *planck_winio_input_hook_open(
    uint64_t target_hwnd, int32_t *err_code_out, uint32_t *win32_err_out,
    uint8_t *err_ptr, size_t err_len);

int32_t planck_winio_input_hook_poll(
    void *ctx, planck_winio_llhook_event_t *events_out, size_t events_cap,
    size_t *count_out, uint32_t timeout_ms);

void planck_winio_input_hook_close(void *ctx);

int32_t planck_winio_input_clip_cursor(
    uint32_t has_rect, int32_t left, int32_t top, int32_t right, int32_t bottom,
    uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len);

int32_t planck_winio_input_set_cursor_pos(
    int32_t x, int32_t y, uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len);

int32_t planck_winio_input_show_cursor(uint32_t show, int32_t *display_count_out);

/* --- Gamepad (ViGEmBus Virtual Gamepad & XInput Capture) --- */
int32_t planck_winio_vigem_is_installed(uint32_t *installed_out);

void *planck_winio_vigem_open(
    int32_t *err_code_out, uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len);

int32_t planck_winio_vigem_plug(
    void *bus_ctx, uint32_t target_type, uint16_t vid, uint16_t pid,
    uint32_t *serial_out, uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len);

int32_t planck_winio_vigem_submit_raw(
    void *bus_ctx, uint32_t ioctl_code, const uint8_t *report_ptr, size_t report_len,
    uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len);

int32_t planck_winio_vigem_poll_rumble(
    void *bus_ctx, uint32_t serial, uint32_t is_ds4,
    uint8_t *large_out, uint8_t *small_out, uint32_t *has_event_out,
    uint32_t timeout_ms, uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len);

int32_t planck_winio_vigem_unplug(
    void *bus_ctx, uint32_t serial, uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len);

void planck_winio_vigem_close(void *bus_ctx);

void *planck_winio_xinput_open(
    int32_t *err_code_out, uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len);

int32_t planck_winio_xinput_controllers(
    void *ctx, planck_winio_xinput_info_t *out_ptr, size_t out_len, size_t *count_out);

int32_t planck_winio_xinput_read(
    void *ctx, uint32_t slot, planck_winio_xinput_state_t *state_out,
    uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len);

int32_t planck_winio_xinput_rumble(
    void *ctx, uint32_t slot, uint16_t left_motor, uint16_t right_motor,
    uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len);

void planck_winio_xinput_close(void *ctx);

/* --- Clipboard (Win32 Message-Only Window Listener & Format I/O) --- */
void *planck_winio_clip_open(
    int32_t *err_code_out, uint32_t *win32_err_out, uint8_t *err_ptr, size_t err_len);

int32_t planck_winio_clip_sequence(void *ctx, uint32_t *seq_out);

int32_t planck_winio_clip_read(
    void *ctx, uint32_t max_bytes, uint8_t *out_ptr, size_t out_cap,
    size_t *out_len, uint64_t *reported_size_out, uint32_t *fmt_out,
    uint32_t *has_item_out, uint8_t *err_ptr, size_t err_len);

int32_t planck_winio_clip_write_text(
    void *ctx, const uint8_t *utf16_ptr, size_t utf16_len,
    uint32_t *seq_after_out, uint8_t *err_ptr, size_t err_len);

int32_t planck_winio_clip_write_image(
    void *ctx, const uint8_t *png_ptr, size_t png_len,
    const uint8_t *dib_ptr, size_t dib_len,
    uint32_t *seq_after_out, uint8_t *err_ptr, size_t err_len);

int32_t planck_winio_clip_poll_changed(
    void *ctx, uint32_t timeout_ms, uint32_t *changed_out, uint32_t *seq_out);

void planck_winio_clip_close(void *ctx);

/* --- Player (D3D11/DXGI SwapChain & DirectComposition Surface Hooks) --- */
void *planck_winio_player_open(
    uint64_t hwnd, uint32_t composite, planck_winio_player_info_t *info_out,
    int32_t *err_code_out, uint32_t *hr_out, uint8_t *err_ptr, size_t err_len);

void *planck_winio_player_open_video(
    uint64_t hwnd, uint64_t device, planck_winio_player_info_t *info_out);

/* `sample` is the Media Foundation sample the picture is in, held until the next one is shown,
 * or 0: then the picture is copied. */
int32_t planck_winio_player_present_slice(
    void *ctx, uint64_t texture_ptr, uint32_t subresource_slice, uint64_t sample,
    uint32_t width, uint32_t height, uint32_t sync_interval, uint32_t present_flags,
    uint32_t *hr_out, uint8_t *err_ptr, size_t err_len);

int32_t planck_winio_player_present_tracked(
    void *ctx, uint64_t texture_ptr, uint32_t subresource_slice, uint64_t sample,
    uint32_t width, uint32_t height, uint32_t sync_interval, uint32_t present_flags,
    uint64_t frame_id, uint32_t *hr_out, uint8_t *err_ptr, size_t err_len);

/* OK means one new observation. Positive means no usable observation.
 * The timestamp and frequency are signed 64-bit performance-counter values. */
int32_t planck_winio_player_poll_presentation(
    void *ctx, uint64_t *frame_id_out, int64_t *refresh_qpc_out,
    int64_t *qpc_frequency_out);

int32_t planck_winio_player_resize(
    void *ctx, uint32_t width, uint32_t height,
    uint32_t *hr_out, uint8_t *err_ptr, size_t err_len);

int32_t planck_winio_player_window_dpi(uint64_t hwnd, uint32_t *dpi_out);

void planck_winio_player_close(void *ctx);

#endif /* PLANCK_WIN_IO_SHIM_H */
