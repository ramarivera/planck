// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

// Portable non-Linux stub for `planck.capture_linux` (X11/Portal/PipeWire).

#if defined(_WIN32)
#include <windows.h>
#else
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <time.h>
#endif

#include <stddef.h>
#include <stdint.h>
#include <string.h>

static void cap_set_err(uint8_t *buf, size_t cap, const char *msg) {
    if (!buf || cap == 0) return;
    size_t n = strlen(msg);
    if (n >= cap) n = cap - 1u;
    memcpy(buf, msg, n);
    buf[n] = 0;
}

uint64_t planck_x11_mono_ns(void) {
#if defined(_WIN32)
    LARGE_INTEGER freq, ctr;
    if (!QueryPerformanceFrequency(&freq) || freq.QuadPart == 0 || !QueryPerformanceCounter(&ctr)) {
        return 0u;
    }
    // Whole seconds first: the counter times a billion overflows after 15 minutes of uptime.
    return (uint64_t)(ctr.QuadPart / freq.QuadPart * 1000000000LL + ctr.QuadPart % freq.QuadPart * 1000000000LL / freq.QuadPart);
#else
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0u;
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
#endif
}

void planck_x11_sleep_ns(uint64_t ns) {
    if (ns == 0u) return;
#if defined(_WIN32)
    DWORD ms = (DWORD)((ns + 999999ULL) / 1000000ULL);
    Sleep(ms);
#else
    struct timespec req;
    req.tv_sec = (time_t)(ns / 1000000000ULL);
    req.tv_nsec = (long)(ns % 1000000000ULL);
    while (nanosleep(&req, &req) == -1 && errno == EINTR) {}
#endif
}

int32_t planck_x11_available(void) { return 0; }
int32_t planck_x11_is_xwayland(void) { return 0; }

int32_t planck_x11_list_displays(uint8_t *out, size_t out_cap, size_t *needed_out, uint8_t *err_out, size_t err_cap) {
    (void)out; (void)out_cap;
    if (needed_out) *needed_out = 0u;
    cap_set_err(err_out, err_cap, "x11 capture is Linux-only");
    return -11;
}

int32_t planck_x11_resource_manager(uint8_t *out, size_t out_cap, size_t *needed_out) {
    (void)out; (void)out_cap;
    if (needed_out) *needed_out = 0u;
    return -11;
}

int32_t planck_x11_pointer(int32_t *x_out, int32_t *y_out, uint8_t *err_out, size_t err_cap) {
    if (x_out) *x_out = 0;
    if (y_out) *y_out = 0;
    cap_set_err(err_out, err_cap, "x11 capture is Linux-only");
    return -11;
}

int32_t planck_x11_cursor_image(
    uint32_t with_pixels,
    int32_t *meta_out, size_t meta_len,
    uint64_t *serial_out,
    uint32_t *pixels_out, size_t pixels_len,
    size_t *pixels_needed_out,
    uint8_t *err_out, size_t err_cap
) {
    (void)with_pixels; (void)meta_out; (void)meta_len; (void)pixels_out; (void)pixels_len;
    if (serial_out) *serial_out = 0u;
    if (pixels_needed_out) *pixels_needed_out = 0u;
    cap_set_err(err_out, err_cap, "x11 capture is Linux-only");
    return -11;
}

uint8_t *planck_x11_source_open(
    int32_t x, int32_t y, uint32_t width, uint32_t height,
    uint32_t *pitch_out, uint64_t *cpu_addr_out,
    uint8_t *err_out, size_t err_cap
) {
    (void)x; (void)y; (void)width; (void)height;
    if (pitch_out) *pitch_out = 0u;
    if (cpu_addr_out) *cpu_addr_out = 0u;
    cap_set_err(err_out, err_cap, "x11 capture is Linux-only");
    return NULL;
}

int32_t planck_x11_source_grab(uint8_t *src, uint64_t *presented_ns_out, uint64_t *acquired_ns_out, uint32_t *x_error_out) {
    (void)src;
    if (presented_ns_out) *presented_ns_out = 0u;
    if (acquired_ns_out) *acquired_ns_out = 0u;
    if (x_error_out) *x_error_out = 0u;
    return -11;
}

const uint8_t *planck_x11_source_pixels(
    uint8_t *src, uint32_t width, uint32_t height, uint32_t pitch, size_t *size
) {
    (void)src; (void)width; (void)height; (void)pitch; (void)size;
    return NULL;
}

int32_t planck_x11_source_copy_pixels(uint8_t *src, uint8_t *dst, size_t dst_len) {
    (void)src; (void)dst; (void)dst_len;
    return -11;
}

void planck_x11_source_close(uint8_t *src) { (void)src; }

int32_t planck_portal_random_bytes(uint8_t *out, size_t len) {
    if (!out) return -1;
    uint64_t x = planck_x11_mono_ns() ^ 0x9e3779b97f4a7c15ULL;
    for (size_t i = 0; i < len; i++) {
        x ^= x >> 12; x ^= x << 25; x ^= x >> 27;
        out[i] = (uint8_t)((x * 2685821657736338717ULL) >> 56);
    }
    return 0;
}

int32_t planck_portal_less_motion(uint32_t timeout_ms) { (void)timeout_ms; return -1; }

int32_t planck_portal_available(uint32_t timeout_ms, uint8_t *err_out, size_t err_cap) {
    (void)timeout_ms;
    cap_set_err(err_out, err_cap, "xdg portal capture is Linux-only");
    return -11;
}

uint8_t *planck_portal_screencast_start(
    const uint8_t *restore_token, size_t restore_token_len,
    uint32_t timeout_ms,
    uint32_t *node_out, int32_t *fd_out,
    int32_t *geom_out, size_t geom_len,
    uint8_t *new_token_out, size_t new_token_cap, size_t *new_token_len_out,
    uint8_t *err_out, size_t err_cap
) {
    (void)restore_token; (void)restore_token_len; (void)timeout_ms;
    (void)geom_out; (void)geom_len; (void)new_token_out; (void)new_token_cap;
    if (node_out) *node_out = 0u;
    if (fd_out) *fd_out = -1;
    if (new_token_len_out) *new_token_len_out = 0u;
    cap_set_err(err_out, err_cap, "xdg portal capture is Linux-only");
    return NULL;
}

void planck_portal_screencast_close(uint8_t *sess) { (void)sess; }

int32_t planck_portal_ask(const uint8_t *token, size_t token_len, uint32_t timeout_ms) {
    (void)token; (void)token_len; (void)timeout_ms;
    return 0;
}

uint8_t *planck_portal_answer(
    int32_t *asked, uint32_t *node_out, int32_t *fd_out, int32_t *geom_out, size_t geom_len,
    uint8_t *token_out, size_t token_cap, size_t *token_len_out, uint8_t *err_out, size_t err_cap
) {
    (void)node_out; (void)fd_out; (void)geom_out; (void)geom_len; (void)token_out; (void)token_cap;
    (void)token_len_out; (void)err_out; (void)err_cap;
    if (asked) *asked = 0;
    return NULL;
}

void planck_portal_drop(void) {}
void planck_portal_ask_anew(void) {}
uint8_t *planck_portal_outputs_open(void) { return NULL; }
int32_t planck_portal_outputs_lost(uint8_t *o) { (void)o; return 0; }
void planck_portal_outputs_alive(uint8_t *o) { (void)o; }
void planck_portal_outputs_close(uint8_t *o) { (void)o; }
int32_t planck_portal_screencast_ended(uint8_t *sess, uint32_t wait_ms) { (void)sess; (void)wait_ms; return 0; }

int32_t planck_pw_available(uint8_t *ver_out, size_t ver_cap, size_t *ver_len_out) {
    (void)ver_out; (void)ver_cap;
    if (ver_len_out) *ver_len_out = 0u;
    return -11;
}

uint8_t *planck_pw_stream_open(
    int32_t pw_fd, uint32_t node_id,
    const uint8_t *param0, size_t param0_len,
    const uint8_t *param1, size_t param1_len,
    uint32_t timeout_ms,
    uint32_t *width_out, uint32_t *height_out,
    uint32_t *fourcc_out, uint64_t *modifier_out, uint32_t *has_modifier_out,
    uint8_t *err_out, size_t err_cap
) {
    (void)pw_fd; (void)node_id; (void)param0; (void)param0_len;
    (void)param1; (void)param1_len; (void)timeout_ms;
    if (width_out) *width_out = 0u;
    if (height_out) *height_out = 0u;
    if (fourcc_out) *fourcc_out = 0u;
    if (modifier_out) *modifier_out = 0u;
    if (has_modifier_out) *has_modifier_out = 0u;
    cap_set_err(err_out, err_cap, "pipewire capture is Linux-only");
    return NULL;
}

int32_t planck_pw_stream_next(
    uint8_t *stream, uint32_t timeout_ms,
    uint32_t *fourcc_out, uint64_t *modifier_out,
    uint32_t *width_out, uint32_t *height_out, uint32_t *planes_out,
    int32_t *fds_out, size_t fds_len,
    uint32_t *offsets_out, size_t offsets_len,
    uint32_t *pitches_out, size_t pitches_len,
    uint32_t *memory_out, uint64_t *serial_out, uint64_t *cpu_addr_out,
    uint64_t *presented_ns_out, uint64_t *acquired_ns_out,
    uint8_t *err_out, size_t err_cap
) {
    (void)stream; (void)timeout_ms; (void)fds_out; (void)fds_len;
    (void)offsets_out; (void)offsets_len; (void)pitches_out; (void)pitches_len;
    if (fourcc_out) *fourcc_out = 0u;
    if (modifier_out) *modifier_out = 0u;
    if (width_out) *width_out = 0u;
    if (height_out) *height_out = 0u;
    if (planes_out) *planes_out = 0u;
    if (memory_out) *memory_out = 0u;
    if (serial_out) *serial_out = 0u;
    if (cpu_addr_out) *cpu_addr_out = 0u;
    if (presented_ns_out) *presented_ns_out = 0u;
    if (acquired_ns_out) *acquired_ns_out = 0u;
    cap_set_err(err_out, err_cap, "pipewire capture is Linux-only");
    return -11;
}

int32_t planck_pw_stream_release(uint8_t *stream) { (void)stream; return -11; }
const uint8_t *planck_pw_stream_pixels(
    uint8_t *stream, uint32_t width, uint32_t height, uint32_t pitch, size_t *size
) {
    (void)stream; (void)width; (void)height; (void)pitch; (void)size;
    return NULL;
}
void planck_pw_stream_close(uint8_t *stream) { (void)stream; }

int32_t planck_ext_copy_available(void) { return 0; }
uint64_t planck_ext_copy_open_count(void) { return 0u; }
uint64_t planck_ext_copy_active_count(void) { return 0u; }

int32_t planck_ext_copy_list_displays(
    uint8_t *out, size_t out_cap, size_t *needed_out, uint8_t *err_out, size_t err_cap
) {
    (void)out; (void)out_cap;
    if (needed_out) *needed_out = 0u;
    cap_set_err(err_out, err_cap, "ext-copy capture is Linux-only");
    return -11;
}

uint8_t *planck_ext_copy_open(
    const uint8_t *id, size_t id_len, uint32_t fps,
    int32_t *geom_out, size_t geom_len,
    uint32_t *refresh_centihz_out, uint32_t *fourcc_out, uint32_t *stride_out,
    uint8_t *resolved_id_out, size_t resolved_id_cap, size_t *resolved_id_len_out,
    uint8_t *resolved_name_out, size_t resolved_name_cap, size_t *resolved_name_len_out,
    int32_t *err_code_out, uint8_t *err_out, size_t err_cap
) {
    (void)id; (void)id_len; (void)fps; (void)geom_out; (void)geom_len;
    (void)resolved_id_out; (void)resolved_id_cap;
    (void)resolved_name_out; (void)resolved_name_cap;
    if (refresh_centihz_out) *refresh_centihz_out = 0u;
    if (fourcc_out) *fourcc_out = 0u;
    if (stride_out) *stride_out = 0u;
    if (resolved_id_len_out) *resolved_id_len_out = 0u;
    if (resolved_name_len_out) *resolved_name_len_out = 0u;
    if (err_code_out) *err_code_out = -11;
    cap_set_err(err_out, err_cap, "ext-copy capture is Linux-only");
    return NULL;
}

int32_t planck_ext_copy_next(
    uint8_t *raw, uint32_t timeout_ms,
    uint32_t *fourcc_out, uint32_t *width_out, uint32_t *height_out, uint32_t *stride_out,
    uint64_t *serial_out, uint64_t *cpu_addr_out,
    uint64_t *presented_ns_out, uint64_t *acquired_ns_out,
    uint8_t *err_out, size_t err_cap
) {
    (void)raw; (void)timeout_ms;
    if (fourcc_out) *fourcc_out = 0u;
    if (width_out) *width_out = 0u;
    if (height_out) *height_out = 0u;
    if (stride_out) *stride_out = 0u;
    if (serial_out) *serial_out = 0u;
    if (cpu_addr_out) *cpu_addr_out = 0u;
    if (presented_ns_out) *presented_ns_out = 0u;
    if (acquired_ns_out) *acquired_ns_out = 0u;
    cap_set_err(err_out, err_cap, "ext-copy capture is Linux-only");
    return -11;
}

int32_t planck_ext_copy_repeat_last(
    uint8_t *raw,
    uint32_t *fourcc_out, uint32_t *width_out, uint32_t *height_out, uint32_t *stride_out,
    uint64_t *serial_out, uint64_t *cpu_addr_out,
    uint64_t *presented_ns_out, uint64_t *acquired_ns_out,
    uint8_t *err_out, size_t err_cap
) {
    (void)raw;
    if (fourcc_out) *fourcc_out = 0u;
    if (width_out) *width_out = 0u;
    if (height_out) *height_out = 0u;
    if (stride_out) *stride_out = 0u;
    if (serial_out) *serial_out = 0u;
    if (cpu_addr_out) *cpu_addr_out = 0u;
    if (presented_ns_out) *presented_ns_out = 0u;
    if (acquired_ns_out) *acquired_ns_out = 0u;
    cap_set_err(err_out, err_cap, "ext-copy capture is Linux-only");
    return -11;
}

const uint8_t *planck_ext_copy_pixels(
    uint8_t *raw, uint32_t width, uint32_t height, uint32_t pitch, size_t *size_out
) {
    (void)raw; (void)width; (void)height; (void)pitch; (void)size_out;
    return NULL;
}

int32_t planck_ext_copy_copy_pixels(uint8_t *raw, uint8_t *dst, size_t dst_len) {
    (void)raw; (void)dst; (void)dst_len;
    return -11;
}

void planck_ext_copy_release(uint8_t *raw) { (void)raw; }
void planck_ext_copy_close(uint8_t *raw) { (void)raw; }
