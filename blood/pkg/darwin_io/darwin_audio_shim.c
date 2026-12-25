/* Copyright 2026 Planck Contributors. Licensed under Apache-2.0. */
/* Portable non-Apple C11 stubs for `darwin_audio_shim`. */

#include "darwin_io_shim.h"
#include <string.h>

static void set_unsup(uint8_t *err_ptr, size_t err_len, const char *op) {
    if (!err_ptr || err_len == 0) return;
    const char *prefix = "macOS CoreAudio/AudioToolbox unavailable on this platform: ";
    size_t plen = strlen(prefix);
    size_t olen = op ? strlen(op) : 0;
    size_t pos = 0;
    for (size_t i = 0; i < plen && pos + 1 < err_len; i++) err_ptr[pos++] = (uint8_t)prefix[i];
    for (size_t i = 0; i < olen && pos + 1 < err_len; i++) err_ptr[pos++] = (uint8_t)op[i];
    err_ptr[pos] = 0;
}

int32_t planck_darwin_audio_list_devices(
    uint32_t is_input, uint8_t *out_ptr, size_t out_len, size_t *needed_out,
    uint8_t *err_ptr, size_t err_len) {
    (void)is_input; (void)out_ptr; (void)out_len;
    if (needed_out) *needed_out = 0;
    set_unsup(err_ptr, err_len, "audio_list_devices");
    return PLANCK_DARWIN_ERR_UNSUPPORTED;
}

int32_t planck_darwin_audio_running_apps(
    uint8_t *out_ptr, size_t out_len, size_t *needed_out,
    uint8_t *err_ptr, size_t err_len) {
    (void)out_ptr; (void)out_len;
    if (needed_out) *needed_out = 0;
    set_unsup(err_ptr, err_len, "audio_running_apps");
    return PLANCK_DARWIN_ERR_UNSUPPORTED;
}

int32_t planck_darwin_audio_mute_default_output(
    uint32_t *dev_id_out, uint32_t *ch_mask_out, uint32_t *prev_mask_out,
    uint8_t *err_ptr, size_t err_len) {
    if (dev_id_out) *dev_id_out = 0;
    if (ch_mask_out) *ch_mask_out = 0;
    if (prev_mask_out) *prev_mask_out = 0;
    set_unsup(err_ptr, err_len, "audio_mute_default_output");
    return PLANCK_DARWIN_ERR_UNSUPPORTED;
}

int32_t planck_darwin_audio_restore_output_mute(
    uint32_t dev_id, uint32_t ch_mask, uint32_t prev_mask,
    uint8_t *err_ptr, size_t err_len) {
    (void)dev_id; (void)ch_mask; (void)prev_mask;
    set_unsup(err_ptr, err_len, "audio_restore_output_mute");
    return PLANCK_DARWIN_ERR_UNSUPPORTED;
}

void *planck_darwin_audio_tap_open(
    const int32_t *exclude_pids_ptr, size_t exclude_pids_len,
    int32_t *err_code_out, uint8_t *err_ptr, size_t err_len) {
    (void)exclude_pids_ptr; (void)exclude_pids_len;
    if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_UNSUPPORTED;
    set_unsup(err_ptr, err_len, "audio_tap_open");
    return NULL;
}

int32_t planck_darwin_audio_tap_read(
    void *ctx, int16_t *pcm_ptr, size_t pcm_len, int64_t *pts_ns_out,
    uint32_t timeout_ms, uint8_t *err_ptr, size_t err_len) {
    (void)ctx; (void)pcm_ptr; (void)pcm_len; (void)timeout_ms;
    if (pts_ns_out) *pts_ns_out = 0;
    set_unsup(err_ptr, err_len, "audio_tap_read");
    return PLANCK_DARWIN_ERR_UNSUPPORTED;
}

void planck_darwin_audio_tap_stop(void *ctx) { (void)ctx; }
void planck_darwin_audio_tap_close(void *ctx) { (void)ctx; }

void *planck_darwin_audio_sck_open(
    int32_t *err_code_out, uint8_t *err_ptr, size_t err_len) {
    if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_UNSUPPORTED;
    set_unsup(err_ptr, err_len, "audio_sck_open");
    return NULL;
}

int32_t planck_darwin_audio_sck_read(
    void *ctx, int16_t *pcm_ptr, size_t pcm_len, int64_t *pts_ns_out,
    uint64_t *rejected_out, uint32_t timeout_ms, uint8_t *err_ptr, size_t err_len) {
    (void)ctx; (void)pcm_ptr; (void)pcm_len; (void)timeout_ms;
    if (pts_ns_out) *pts_ns_out = 0;
    if (rejected_out) *rejected_out = 0;
    set_unsup(err_ptr, err_len, "audio_sck_read");
    return PLANCK_DARWIN_ERR_UNSUPPORTED;
}

void planck_darwin_audio_sck_stop(void *ctx) { (void)ctx; }
void planck_darwin_audio_sck_close(void *ctx) { (void)ctx; }

void *planck_darwin_audio_mic_open(
    const uint8_t *uid_ptr, size_t uid_len,
    int32_t *err_code_out, uint8_t *err_ptr, size_t err_len) {
    (void)uid_ptr; (void)uid_len;
    if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_UNSUPPORTED;
    set_unsup(err_ptr, err_len, "audio_mic_open");
    return NULL;
}

int32_t planck_darwin_audio_mic_read(
    void *ctx, int16_t *pcm_ptr, size_t pcm_len, int64_t *pts_ns_out,
    uint32_t timeout_ms, uint8_t *err_ptr, size_t err_len) {
    (void)ctx; (void)pcm_ptr; (void)pcm_len; (void)timeout_ms;
    if (pts_ns_out) *pts_ns_out = 0;
    set_unsup(err_ptr, err_len, "audio_mic_read");
    return PLANCK_DARWIN_ERR_UNSUPPORTED;
}

void planck_darwin_audio_mic_stop(void *ctx) { (void)ctx; }
void planck_darwin_audio_mic_close(void *ctx) { (void)ctx; }

void *planck_darwin_audio_sink_open(
    const uint8_t *uid_ptr, size_t uid_len, uint32_t channels,
    uint32_t device_buf_ms, uint32_t max_queue_ms,
    int32_t *err_code_out, uint8_t *err_ptr, size_t err_len) {
    (void)uid_ptr; (void)uid_len; (void)channels;
    (void)device_buf_ms; (void)max_queue_ms;
    if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_UNSUPPORTED;
    set_unsup(err_ptr, err_len, "audio_sink_open");
    return NULL;
}

int32_t planck_darwin_audio_sink_write(
    void *ctx, const int16_t *pcm_ptr, size_t pcm_len,
    uint8_t *err_ptr, size_t err_len) {
    (void)ctx; (void)pcm_ptr; (void)pcm_len;
    set_unsup(err_ptr, err_len, "audio_sink_write");
    return PLANCK_DARWIN_ERR_UNSUPPORTED;
}

int32_t planck_darwin_audio_sink_stats(
    void *ctx, uint64_t *queued_samples_out, uint64_t *dropped_samples_out,
    uint32_t *stalled_out) {
    (void)ctx;
    if (queued_samples_out) *queued_samples_out = 0;
    if (dropped_samples_out) *dropped_samples_out = 0;
    if (stalled_out) *stalled_out = 0;
    return PLANCK_DARWIN_ERR_UNSUPPORTED;
}

void planck_darwin_audio_sink_close(void *ctx) { (void)ctx; }
