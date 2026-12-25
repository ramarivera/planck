/* Copyright 2026 Planck Contributors. Licensed under Apache-2.0. */
/* Portable non-Windows C11 stubs for `planck.win_io` audio (WASAPI) symbols. */

#include "win_io_shim.h"
#include <string.h>

static void win_audio_stub_set_unsup(uint8_t *err_ptr, size_t err_len, const char *op) {
    if (!err_ptr || err_len == 0) {
        return;
    }
    const char *prefix = "Windows WASAPI audio unavailable on this platform: ";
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

int32_t planck_winio_audio_list_devices(
    uint32_t is_input, uint8_t *out_ptr, size_t out_len, size_t *needed_out,
    uint8_t *err_ptr, size_t err_len) {
    (void)is_input;
    (void)out_ptr;
    (void)out_len;
    if (needed_out) {
        *needed_out = 0;
    }
    win_audio_stub_set_unsup(err_ptr, err_len, "audio_list_devices");
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_winio_audio_running_apps(
    uint8_t *out_ptr, size_t out_len, size_t *needed_out,
    uint8_t *err_ptr, size_t err_len) {
    (void)out_ptr;
    (void)out_len;
    if (needed_out) {
        *needed_out = 0;
    }
    win_audio_stub_set_unsup(err_ptr, err_len, "audio_running_apps");
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_winio_audio_planck_driver_installed(
    uint32_t *installed_out, uint8_t *err_ptr, size_t err_len) {
    if (installed_out) {
        *installed_out = 0;
    }
    win_audio_stub_set_unsup(err_ptr, err_len, "audio_planck_driver_installed");
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_winio_audio_read_endpoint(
    const uint8_t *id_ptr, size_t id_len, planck_winio_endpoint_state_t *state_out,
    uint32_t *hr_out, uint8_t *err_ptr, size_t err_len) {
    (void)id_ptr;
    (void)id_len;
    if (state_out) {
        memset(state_out, 0, sizeof(*state_out));
    }
    if (hr_out) {
        *hr_out = 0;
    }
    win_audio_stub_set_unsup(err_ptr, err_len, "audio_read_endpoint");
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_winio_audio_mute_default_output(
    uint8_t *id_out, size_t id_cap, size_t *id_len_out, uint32_t *was_muted_out,
    uint32_t *hr_out, uint8_t *err_ptr, size_t err_len) {
    if (id_out && id_cap > 0) {
        id_out[0] = 0;
    }
    if (id_len_out) {
        *id_len_out = 0;
    }
    if (was_muted_out) {
        *was_muted_out = 0;
    }
    if (hr_out) {
        *hr_out = 0;
    }
    win_audio_stub_set_unsup(err_ptr, err_len, "audio_mute_default_output");
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_winio_audio_set_mute(
    const uint8_t *id_ptr, size_t id_len, uint32_t mute,
    uint32_t *hr_out, uint8_t *err_ptr, size_t err_len) {
    (void)id_ptr;
    (void)id_len;
    (void)mute;
    if (hr_out) {
        *hr_out = 0;
    }
    win_audio_stub_set_unsup(err_ptr, err_len, "audio_set_mute");
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

void *planck_winio_audio_capture_open(
    uint32_t is_mic, uint32_t endpoint_only, const uint8_t *id_ptr, size_t id_len,
    uint32_t *mode_out, uint32_t *channels_out, int32_t *err_code_out,
    uint32_t *hr_out, uint8_t *err_ptr, size_t err_len) {
    (void)is_mic;
    (void)endpoint_only;
    (void)id_ptr;
    (void)id_len;
    if (mode_out) {
        *mode_out = 0;
    }
    if (channels_out) {
        *channels_out = 0;
    }
    if (err_code_out) {
        *err_code_out = PLANCK_WIN_ERR_UNSUPPORTED;
    }
    if (hr_out) {
        *hr_out = 0;
    }
    win_audio_stub_set_unsup(err_ptr, err_len, "audio_capture_open");
    return NULL;
}

int32_t planck_winio_audio_capture_read(
    void *ctx, int16_t *pcm_ptr, size_t pcm_len, int64_t *pts_ns_out,
    uint32_t timeout_ms, uint32_t *hr_out, uint8_t *err_ptr, size_t err_len) {
    (void)ctx;
    (void)pcm_ptr;
    (void)pcm_len;
    (void)timeout_ms;
    if (pts_ns_out) {
        *pts_ns_out = 0;
    }
    if (hr_out) {
        *hr_out = 0;
    }
    win_audio_stub_set_unsup(err_ptr, err_len, "audio_capture_read");
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

void planck_winio_audio_capture_stop(void *ctx) {
    (void)ctx;
}

void planck_winio_audio_capture_close(void *ctx) {
    (void)ctx;
}

void *planck_winio_audio_sink_open(
    const uint8_t *id_ptr, size_t id_len, uint32_t channels, uint32_t is_mic,
    float input_gain_db, uint32_t max_queue_ms, int32_t *err_code_out,
    uint32_t *hr_out, uint8_t *err_ptr, size_t err_len) {
    (void)id_ptr;
    (void)id_len;
    (void)channels;
    (void)is_mic;
    (void)input_gain_db;
    (void)max_queue_ms;
    if (err_code_out) {
        *err_code_out = PLANCK_WIN_ERR_UNSUPPORTED;
    }
    if (hr_out) {
        *hr_out = 0;
    }
    win_audio_stub_set_unsup(err_ptr, err_len, "audio_sink_open");
    return NULL;
}

int32_t planck_winio_audio_sink_write(
    void *ctx, const int16_t *pcm_ptr, size_t pcm_len,
    uint8_t *err_ptr, size_t err_len) {
    (void)ctx;
    (void)pcm_ptr;
    (void)pcm_len;
    win_audio_stub_set_unsup(err_ptr, err_len, "audio_sink_write");
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

int32_t planck_winio_audio_sink_stats(
    void *ctx, uint64_t *queued_samples_out, uint64_t *dropped_samples_out,
    uint32_t *stopped_out) {
    (void)ctx;
    if (queued_samples_out) {
        *queued_samples_out = 0;
    }
    if (dropped_samples_out) {
        *dropped_samples_out = 0;
    }
    if (stopped_out) {
        *stopped_out = 0;
    }
    return PLANCK_WIN_ERR_UNSUPPORTED;
}

void planck_winio_audio_sink_close(void *ctx) {
    (void)ctx;
}
