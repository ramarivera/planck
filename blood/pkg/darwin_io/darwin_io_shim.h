/* Copyright 2026 Planck Contributors. Licensed under Apache-2.0. */
/* Shared C11 ABI between Blood `planck.darwin_io.Native`, real macOS Objective-C
 * framework shims (`darwin_*_shim.m`), and portable Linux/Windows stubs (`darwin_*_shim.c`). */

#ifndef PLANCK_DARWIN_IO_SHIM_H
#define PLANCK_DARWIN_IO_SHIM_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Unified status codes matching `blood/pkg/darwin_io/ffi.blood`. */
#define PLANCK_DARWIN_OK              0
#define PLANCK_DARWIN_ERR_INVALID    -1
#define PLANCK_DARWIN_ERR_NOMEM      -2
#define PLANCK_DARWIN_ERR_NOT_FOUND  -3
#define PLANCK_DARWIN_ERR_CLOSED     -4
#define PLANCK_DARWIN_ERR_BUSY       -5
#define PLANCK_DARWIN_ERR_TIMEOUT    -6
#define PLANCK_DARWIN_ERR_NOT_TRUSTED -7
#define PLANCK_DARWIN_ERR_HDR_10BIT  -8
#define PLANCK_DARWIN_ERR_FORMAT     -9
#define PLANCK_DARWIN_ERR_TOO_LARGE  -10
#define PLANCK_DARWIN_ERR_CONCEALED  -11
#define PLANCK_DARWIN_ERR_STALLED    -12
#define PLANCK_DARWIN_ERR_BACKEND    -13
#define PLANCK_DARWIN_ERR_NOT_CONN   -14
#define PLANCK_DARWIN_ERR_UNSUPPORTED -100

/* Clipboard item format wire codes (matching `planck.clipboard.Format`). */
#define PLANCK_DARWIN_CLIP_TEXT 1u
#define PLANCK_DARWIN_CLIP_PNG  2u

/* PyroWave Metal compute pipeline indices. */
#define PLANCK_DARWIN_PYRO_PIPE_CLEAR   0u
#define PLANCK_DARWIN_PYRO_PIPE_DEQUANT 1u
#define PLANCK_DARWIN_PYRO_PIPE_IDWT    2u
#define PLANCK_DARWIN_PYRO_PIPE_YUV2RGB 3u

/* C-ABI HID element descriptor from IOHIDManager (`gamepad_darwin.blood`). */
typedef struct planck_darwin_hid_elem {
    uint32_t page;
    uint32_t usage;
    uint32_t cookie;
    int32_t logical_min;
    int32_t logical_max;
    uint32_t pad0;
    uint64_t elem_handle;
} planck_darwin_hid_elem_t;

/* C-ABI Metal GPU descriptor (`gpu_link_darwin.blood`). */
typedef struct planck_darwin_gpu_info {
    uint64_t registry_id;
    uint64_t vram_bytes;
    uint32_t flags; /* bit0: unified, bit1: low_power, bit2: removable, bit3: headless */
    uint32_t name_len;
    uint8_t name[128];
} planck_darwin_gpu_info_t;

/* C-ABI macOS interface link descriptor (`gpu_link_darwin.blood`). */
typedef struct planck_darwin_link_info {
    uint32_t if_index;
    int32_t media_active;
    int32_t media_current;
    uint32_t media_valid;
    uint64_t baudrate_bps;
    int64_t mtu;
    uint32_t sc_type_len;
    uint32_t pad0;
    uint8_t sc_type[64];
} planck_darwin_link_info_t;

/* C-ABI HUD overlay rect matching `gpusurface.OverlayRect` (52 bytes). */
typedef struct planck_darwin_overlay_rect {
    float x;
    float y;
    float w;
    float h;
    float radius;
    float r;
    float g;
    float b;
    float a;
    float u0;
    float v0;
    float u1;
    float v1;
} planck_darwin_overlay_rect_t;

/* C-ABI Core Animation presented completion event (`present_darwin.blood`). */
typedef struct planck_darwin_present_event {
    int64_t tag;
    int64_t submitted_ns;
    int64_t gpu_done_ns;
    int64_t presented_ns;
} planck_darwin_present_event_t;

/* C-ABI PyroWave parsed block record matching `planck.pyrowave.Rec` (16 bytes). */
typedef struct planck_darwin_pyro_rec {
    uint32_t word_off;
    uint32_t word_len;
    uint32_t block;
    uint32_t band;
} planck_darwin_pyro_rec_t;

/* C-ABI PyroWave shader constant buffer matching `struct Params` in
 * `pkg/pyrowave/shaders/msl/decode.metal` byte-for-byte (80 bytes). */
typedef struct planck_darwin_pyro_params {
    int32_t image_w;
    int32_t image_h;
    int32_t plane_w;
    int32_t plane_h;
    uint32_t in_off;
    uint32_t chroma_420;
    uint32_t total_blocks;
    uint32_t budget_words;
    uint32_t out_off[4];
    uint32_t seq;
    uint32_t num_bands;
    float kr;
    float kb;
    int32_t chroma_w;
    int32_t chroma_h;
    uint32_t groups_x;
    uint32_t ten_bit;
} planck_darwin_pyro_params_t;

/* One Metal compute dispatch step produced by pure-Blood `build_dispatch_steps`. */
typedef struct planck_darwin_pyro_dispatch {
    uint32_t pipe;
    uint32_t groups_x;
    uint32_t groups_y;
    uint32_t threads_x;
    uint32_t threads_y;
    uint32_t pad0;
    planck_darwin_pyro_params_t params;
} planck_darwin_pyro_dispatch_t;

/* ---------- 1. CoreAudio / ScreenCaptureKit / AudioQueue (`darwin_audio_shim`) ---------- */

int32_t planck_darwin_audio_list_devices(
    uint32_t is_input,
    uint8_t *out_ptr,
    size_t out_len,
    size_t *needed_out,
    uint8_t *err_ptr,
    size_t err_len);

int32_t planck_darwin_audio_running_apps(
    uint8_t *out_ptr,
    size_t out_len,
    size_t *needed_out,
    uint8_t *err_ptr,
    size_t err_len);

int32_t planck_darwin_audio_mute_default_output(
    uint32_t *dev_id_out,
    uint32_t *ch_mask_out,
    uint32_t *prev_mask_out,
    uint8_t *err_ptr,
    size_t err_len);

int32_t planck_darwin_audio_restore_output_mute(
    uint32_t dev_id,
    uint32_t ch_mask,
    uint32_t prev_mask,
    uint8_t *err_ptr,
    size_t err_len);

void *planck_darwin_audio_tap_open(
    const int32_t *exclude_pids_ptr,
    size_t exclude_pids_len,
    int32_t *err_code_out,
    uint8_t *err_ptr,
    size_t err_len);

int32_t planck_darwin_audio_tap_read(
    void *ctx,
    int16_t *pcm_ptr,
    size_t pcm_len,
    int64_t *pts_ns_out,
    uint32_t timeout_ms,
    uint8_t *err_ptr,
    size_t err_len);

void planck_darwin_audio_tap_stop(void *ctx);
void planck_darwin_audio_tap_close(void *ctx);

void *planck_darwin_audio_sck_open(
    int32_t *err_code_out,
    uint8_t *err_ptr,
    size_t err_len);

int32_t planck_darwin_audio_sck_read(
    void *ctx,
    int16_t *pcm_ptr,
    size_t pcm_len,
    int64_t *pts_ns_out,
    uint64_t *rejected_out,
    uint32_t timeout_ms,
    uint8_t *err_ptr,
    size_t err_len);

void planck_darwin_audio_sck_stop(void *ctx);
void planck_darwin_audio_sck_close(void *ctx);

void *planck_darwin_audio_mic_open(
    const uint8_t *uid_ptr,
    size_t uid_len,
    int32_t *err_code_out,
    uint8_t *err_ptr,
    size_t err_len);

int32_t planck_darwin_audio_mic_read(
    void *ctx,
    int16_t *pcm_ptr,
    size_t pcm_len,
    int64_t *pts_ns_out,
    uint32_t timeout_ms,
    uint8_t *err_ptr,
    size_t err_len);

void planck_darwin_audio_mic_stop(void *ctx);
void planck_darwin_audio_mic_close(void *ctx);

void *planck_darwin_audio_sink_open(
    const uint8_t *uid_ptr,
    size_t uid_len,
    uint32_t channels,
    uint32_t device_buf_ms,
    uint32_t max_queue_ms,
    int32_t *err_code_out,
    uint8_t *err_ptr,
    size_t err_len);

int32_t planck_darwin_audio_sink_write(
    void *ctx,
    const int16_t *pcm_ptr,
    size_t pcm_len,
    uint8_t *err_ptr,
    size_t err_len);

int32_t planck_darwin_audio_sink_stats(
    void *ctx,
    uint64_t *queued_samples_out,
    uint64_t *dropped_samples_out,
    uint32_t *stalled_out);

void planck_darwin_audio_sink_close(void *ctx);

/* ---------- 2. CGEvent Input & IOHIDManager Gamepad (`darwin_input_shim`) ---------- */

int32_t planck_darwin_input_is_trusted(uint32_t *trusted_out);

int32_t planck_darwin_input_display_bounds(
    uint32_t display_id,
    double *x_out,
    double *y_out,
    double *w_out,
    double *h_out,
    uint8_t *err_ptr,
    size_t err_len);

/* How much brighter than SDR white the main display can go: above 1 on an XDR
 * display, or one in HDR mode. */
double planck_darwin_display_headroom(void);

int32_t planck_darwin_input_main_display_pixel_mode(
    uint32_t *pixel_w_out,
    uint32_t *pixel_h_out,
    double *scale_out,
    double *refresh_hz_out,
    uint8_t *err_ptr,
    size_t err_len);

int32_t planck_darwin_input_cursor_location(
    double *x_out,
    double *y_out,
    uint8_t *err_ptr,
    size_t err_len);

void *planck_darwin_input_open(
    int32_t *err_code_out,
    uint8_t *err_ptr,
    size_t err_len);

int32_t planck_darwin_input_post_key(
    void *ctx,
    uint16_t mac_keycode,
    uint32_t down,
    uint64_t cg_flags,
    uint32_t is_repeat,
    int64_t marker,
    uint8_t *err_ptr,
    size_t err_len);

int32_t planck_darwin_input_post_mouse(
    void *ctx,
    uint32_t cg_event_type,
    double x,
    double y,
    uint32_t button,
    int64_t click_state,
    int64_t dx,
    int64_t dy,
    int64_t marker,
    uint8_t *err_ptr,
    size_t err_len);

int32_t planck_darwin_input_post_scroll(
    void *ctx,
    int32_t wheel1_y,
    int32_t wheel2_x,
    int64_t marker,
    uint8_t *err_ptr,
    size_t err_len);

void planck_darwin_input_close(void *ctx);

/* What poll_values stores for an element that gives no value. */
#define PLANCK_DARWIN_HID_NO_VALUE INT32_MIN

void *planck_darwin_hid_open(
    int32_t *err_code_out,
    uint8_t *err_ptr,
    size_t err_len);

int32_t planck_darwin_hid_list_devices(
    void *ctx,
    uint8_t *out_ptr,
    size_t out_len,
    size_t *needed_out,
    uint8_t *err_ptr,
    size_t err_len);

int32_t planck_darwin_hid_device_elements(
    void *ctx,
    uint64_t dev_handle,
    planck_darwin_hid_elem_t *elems_ptr,
    size_t elems_len,
    size_t *count_out,
    uint8_t *err_ptr,
    size_t err_len);

int32_t planck_darwin_hid_poll_values(
    void *ctx,
    uint64_t dev_handle,
    const uint64_t *elem_handles_ptr,
    size_t elem_handles_len,
    int32_t *values_ptr,
    size_t values_len,
    uint8_t *err_ptr,
    size_t err_len);

int32_t planck_darwin_hid_set_report(
    void *ctx,
    uint64_t dev_handle,
    uint8_t report_id,
    const uint8_t *report_ptr,
    size_t report_len,
    uint8_t *err_ptr,
    size_t err_len);

void planck_darwin_hid_close(void *ctx);

/* ---------- 3. NSPasteboard, IOKit Power, & BSD/SCNetwork LinkInfo (`darwin_desktop_shim`) ---------- */

void *planck_darwin_pb_open(
    const uint8_t *name_ptr,
    size_t name_len,
    int32_t *err_code_out,
    uint8_t *err_ptr,
    size_t err_len);

int32_t planck_darwin_pb_change_count(void *ctx, int64_t *count_out);
int32_t planck_darwin_pb_has_skip_type(void *ctx, uint32_t *skip_out);

int32_t planck_darwin_pb_read(
    void *ctx,
    uint32_t max_size,
    uint8_t *out_ptr,
    size_t out_len,
    size_t *size_out,
    uint8_t *format_out,
    uint32_t *has_item_out,
    uint8_t *err_ptr,
    size_t err_len);

int32_t planck_darwin_pb_write(
    void *ctx,
    uint8_t format,
    const uint8_t *data_ptr,
    size_t data_len,
    uint8_t *err_ptr,
    size_t err_len);

void planck_darwin_pb_close(void *ctx, uint32_t release_globally);

int32_t planck_darwin_power_keep_awake(
    const uint8_t *reason_ptr,
    size_t reason_len,
    uint32_t *assertion_id_out,
    uint8_t *err_ptr,
    size_t err_len);

int32_t planck_darwin_power_release_awake(
    uint32_t assertion_id,
    uint8_t *err_ptr,
    size_t err_len);

int32_t planck_darwin_less_motion(void);
int32_t planck_darwin_power_lock_screen(uint8_t *err_ptr, size_t err_len);

int32_t planck_darwin_link_probe_iface(
    const uint8_t *name_ptr,
    size_t name_len,
    planck_darwin_link_info_t *info_out,
    uint8_t *err_ptr,
    size_t err_len);

int32_t planck_darwin_link_list_ifaces(
    uint8_t *out_ptr,
    size_t out_len,
    size_t *needed_out,
    uint8_t *err_ptr,
    size_t err_len);

/* ---------- 4. Metal Presenter, PyroWave Metal Decoder & GPU Enum (`darwin_metal_shim`) ---------- */

int32_t planck_darwin_mach_now_ns(int64_t *ns_out);

int32_t planck_darwin_metal_list_gpus(
    planck_darwin_gpu_info_t *out_ptr,
    size_t out_len,
    size_t *count_out,
    uint8_t *err_ptr,
    size_t err_len);

void *planck_darwin_present_open(
    uint64_t ns_window,
    uint32_t composite,
    uint32_t drawable_10bit,
    uint32_t hdr10,
    int32_t *err_code_out,
    uint8_t *err_ptr,
    size_t err_len);

int32_t planck_darwin_present_device_handles(
    void *ctx,
    uint64_t *device_out,
    uint64_t *queue_out);

int32_t planck_darwin_present_resize(
    void *ctx,
    uint32_t width,
    uint32_t height,
    uint8_t *err_ptr,
    size_t err_len);

int32_t planck_darwin_present_set_direct(
    void *ctx,
    uint32_t direct,
    uint8_t *err_ptr,
    size_t err_len);

int32_t planck_darwin_present_set_hdr10(
    void *ctx,
    uint32_t hdr10,
    float min_nits,
    float max_nits,
    float max_cll,
    float max_fall,
    uint8_t *err_ptr,
    size_t err_len);

int32_t planck_darwin_present_set_overlay_atlas(
    void *ctx,
    const uint8_t *pix_ptr,
    size_t pix_len,
    uint32_t w,
    uint32_t h,
    uint8_t *err_ptr,
    size_t err_len);

int32_t planck_darwin_present_set_overlay(
    void *ctx,
    const planck_darwin_overlay_rect_t *rects_ptr,
    size_t rects_len,
    uint8_t *err_ptr,
    size_t err_len);

int32_t planck_darwin_present_iosurface(
    void *ctx,
    uint64_t iosurface,
    int64_t tag,
    int64_t *submitted_ns_out,
    int64_t *encoded_ns_out,
    uint8_t *err_ptr,
    size_t err_len);

int32_t planck_darwin_present_texture(
    void *ctx, uint64_t texture, int64_t tag,
    int64_t *submitted_ns_out, int64_t *encoded_ns_out,
    uint8_t *err_ptr, size_t err_len);

int32_t planck_darwin_present_follow(void *ctx);

/* The window's thread only: they reach the presenter that shows in this NSWindow. */
int32_t planck_darwin_window_set_direct(uint64_t ns_window, uint32_t direct);
int32_t planck_darwin_window_direct_size(uint64_t ns_window, uint32_t *w_out, uint32_t *h_out);
int32_t planck_darwin_window_set_rest(
    uint64_t ns_window, const uint8_t *pix_ptr, size_t pix_len, uint32_t w, uint32_t h,
    const planck_darwin_overlay_rect_t *rects_ptr, size_t rects_len);

int32_t planck_darwin_present_drain_events(
    void *ctx,
    planck_darwin_present_event_t *events_ptr,
    size_t events_len,
    size_t *count_out);

int32_t planck_darwin_present_info(
    void *ctx,
    uint32_t *screen_w_out,
    uint32_t *screen_h_out,
    int64_t *refresh_ns_out,
    uint32_t *is_direct_out,
    uint32_t *is_hdr10_out);

void planck_darwin_present_close(void *ctx);

void *planck_darwin_pyro_open(
    uint64_t mtl_device,
    uint64_t mtl_queue,
    const uint8_t *msl_src_ptr,
    size_t msl_src_len,
    uint32_t width,
    uint32_t height,
    uint32_t total_coef_words,
    const uint32_t *band_table_ptr,
    size_t band_table_len,
    uint32_t max_frame_bytes,
    uint32_t max_recs,
    int32_t *err_code_out,
    uint8_t *err_ptr,
    size_t err_len);

/* Has the next picture decoded on the presenter's queue, whose order is all that keeps the two
 * apart, into a texture whose slot isn't among the bits of `busy`. */
int32_t planck_darwin_pyro_aim(void *ctx, uint64_t mtl_queue, uint32_t busy, uint64_t *texture_out);

int32_t planck_darwin_pyro_decode(
    void *ctx,
    const uint8_t *up_ptr,
    size_t up_len,
    const planck_darwin_pyro_rec_t *recs_ptr,
    size_t recs_len,
    const planck_darwin_pyro_dispatch_t *steps_ptr,
    size_t steps_len,
    uint64_t *iosurface_out,
    uint32_t *slot_out,
    uint8_t *err_ptr,
    size_t err_len);

int32_t planck_darwin_pyro_wait(
    void *ctx,
    uint32_t slot,
    double *gpu_secs_out,
    uint8_t *err_ptr,
    size_t err_len);

/* Waits for the slot's picture and copies it out as opaque RGBA. */
int32_t planck_darwin_pyro_read(void *ctx, uint32_t slot, uint8_t *out, size_t cap);

void planck_darwin_pyro_close(void *ctx);

#ifdef __cplusplus
}
#endif

#endif /* PLANCK_DARWIN_IO_SHIM_H */
