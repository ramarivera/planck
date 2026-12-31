// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

#ifndef __linux__
// Portable non-Linux stub for Linux PulseAudio symbols in `planck.audio`.
// macOS uses `planck.darwin_io` (CoreAudio); Windows uses `planck.win_io` (WASAPI).

#if defined(_WIN32)
#include <windows.h>
#else
#define _POSIX_C_SOURCE 200809L
#include <time.h>
#endif

#include <stddef.h>
#include <stdint.h>

#define PULSE_ERR_CONNECT (-3)

int64_t planck_pulse_mono_ns(void) {
#if defined(_WIN32)
    LARGE_INTEGER freq, ctr;
    if (!QueryPerformanceFrequency(&freq) || freq.QuadPart == 0 || !QueryPerformanceCounter(&ctr)) {
        return 1;
    }
    // Whole seconds first: the counter times a billion overflows after 15 minutes of uptime.
    return (int64_t)(ctr.QuadPart / freq.QuadPart * 1000000000LL + ctr.QuadPart % freq.QuadPart * 1000000000LL / freq.QuadPart);
#else
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 1;
    return (int64_t)ts.tv_sec * 1000000000LL + (int64_t)ts.tv_nsec;
#endif
}

int32_t planck_pulse_probe(uint32_t timeout_ms) {
    (void)timeout_ms;
    return PULSE_ERR_CONNECT;
}

int32_t planck_pulse_list_sinks(uint32_t timeout_ms, uint8_t *out, size_t out_cap, size_t *needed_out) {
    (void)timeout_ms; (void)out; (void)out_cap;
    if (needed_out) *needed_out = 0u;
    return PULSE_ERR_CONNECT;
}

int32_t planck_pulse_list_sources(uint32_t timeout_ms, uint8_t *out, size_t out_cap, size_t *needed_out) {
    (void)timeout_ms; (void)out; (void)out_cap;
    if (needed_out) *needed_out = 0u;
    return PULSE_ERR_CONNECT;
}

int32_t planck_pulse_mute_default_sink(
    uint32_t timeout_ms, uint8_t *sink_out, size_t sink_cap, size_t *sink_len_out, uint32_t *was_muted_out
) {
    (void)timeout_ms; (void)sink_out; (void)sink_cap;
    if (sink_len_out) *sink_len_out = 0u;
    if (was_muted_out) *was_muted_out = 0u;
    return PULSE_ERR_CONNECT;
}

int32_t planck_pulse_set_sink_mute(const uint8_t *sink_name, size_t sink_len, uint32_t mute, uint32_t timeout_ms) {
    (void)sink_name; (void)sink_len; (void)mute; (void)timeout_ms;
    return PULSE_ERR_CONNECT;
}

int32_t planck_pulse_sink_exists(const uint8_t *sink_name, size_t sink_len, uint32_t timeout_ms) {
    (void)sink_name; (void)sink_len; (void)timeout_ms;
    return PULSE_ERR_CONNECT;
}

int32_t planck_pulse_source_exists(const uint8_t *source_name, size_t source_len, uint32_t timeout_ms) {
    (void)source_name; (void)source_len; (void)timeout_ms;
    return PULSE_ERR_CONNECT;
}

int32_t planck_pulse_load_module(
    const uint8_t *mod_name, size_t mod_len,
    const uint8_t *args, size_t args_len,
    uint32_t timeout_ms, uint32_t *idx_out
) {
    (void)mod_name; (void)mod_len; (void)args; (void)args_len; (void)timeout_ms;
    if (idx_out) *idx_out = 0u;
    return PULSE_ERR_CONNECT;
}

int32_t planck_pulse_unload_module(uint32_t module_idx, uint32_t timeout_ms) {
    (void)module_idx; (void)timeout_ms;
    return PULSE_ERR_CONNECT;
}

void *planck_pulse_player_open(
    const uint8_t *sink_name, size_t sink_len,
    uint32_t channels, uint32_t device_buffer_ms, uint32_t max_queue_ms, uint32_t virtual_mic,
    uint32_t timeout_ms, int32_t *err_out
) {
    (void)sink_name; (void)sink_len; (void)channels;
    (void)virtual_mic; (void)device_buffer_ms; (void)max_queue_ms; (void)timeout_ms;
    if (err_out) *err_out = PULSE_ERR_CONNECT;
    return NULL;
}

int32_t planck_pulse_player_write(void *ptr, const int16_t *pcm, size_t pcm_len) {
    (void)ptr; (void)pcm; (void)pcm_len;
    return PULSE_ERR_CONNECT;
}

int32_t planck_pulse_player_stats(void *ptr, uint64_t *queued_samples_out, uint64_t *dropped_samples_out) {
    (void)ptr;
    if (queued_samples_out) *queued_samples_out = 0u;
    if (dropped_samples_out) *dropped_samples_out = 0u;
    return PULSE_ERR_CONNECT;
}

void planck_pulse_player_close(void *ptr) { (void)ptr; }

void *planck_pulse_recorder_open(
    uint32_t is_mic, const uint8_t *device_id, size_t device_len,
    uint32_t timeout_ms, int32_t *err_out
) {
    (void)is_mic; (void)device_id; (void)device_len; (void)timeout_ms;
    if (err_out) *err_out = PULSE_ERR_CONNECT;
    return NULL;
}

int32_t planck_pulse_recorder_read(void *ptr, int16_t *pcm_out, size_t pcm_len, int64_t *pts_out, uint32_t timeout_ms) {
    (void)ptr; (void)pcm_out; (void)pcm_len; (void)timeout_ms;
    if (pts_out) *pts_out = 0;
    return PULSE_ERR_CONNECT;
}

void planck_pulse_recorder_stop(void *ptr) { (void)ptr; }
void planck_pulse_recorder_close(void *ptr) { (void)ptr; }

#endif
