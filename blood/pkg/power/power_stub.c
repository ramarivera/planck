// Copyright 2026 Planck Contributors. Licensed under Apache-2.0.
// Non-Linux C11 stub for `planck.power` FFI symbols so cross-platform binaries
// (e.g. `planck_gui`) can depend on `planck.power` alongside `planck.darwin_io`.

#include <stddef.h>
#include <stdint.h>

int32_t planck_power_screensaver_inhibit(
    const uint8_t *app,
    size_t app_len,
    const uint8_t *reason,
    size_t reason_len,
    uint64_t *out_conn,
    uint32_t *out_cookie
) {
    (void)app;
    (void)app_len;
    (void)reason;
    (void)reason_len;
    if (out_conn != NULL) *out_conn = 0;
    if (out_cookie != NULL) *out_cookie = 0;
    return -1;
}

int32_t planck_power_screensaver_uninhibit(uint64_t conn, uint32_t cookie) {
    (void)conn;
    (void)cookie;
    return -1;
}

int32_t planck_power_logind_inhibit(
    const uint8_t *what,
    size_t what_len,
    const uint8_t *who,
    size_t who_len,
    const uint8_t *why,
    size_t why_len,
    const uint8_t *mode,
    size_t mode_len,
    uint64_t *out_conn,
    int32_t *out_fd
) {
    (void)what;
    (void)what_len;
    (void)who;
    (void)who_len;
    (void)why;
    (void)why_len;
    (void)mode;
    (void)mode_len;
    if (out_conn != NULL) *out_conn = 0;
    if (out_fd != NULL) *out_fd = -1;
    return -1;
}

int32_t planck_power_logind_uninhibit(uint64_t conn, int32_t fd) {
    (void)conn;
    (void)fd;
    return -1;
}

int32_t planck_power_logind_lock_session(void) {
    return -1;
}
