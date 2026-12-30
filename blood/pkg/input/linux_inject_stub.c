// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// Non-Linux builds link the same ABI. Never report success for a Linux backend.
#include <stddef.h>
#include <stdint.h>

int32_t planck_xtest_open(uint64_t *out_handle) { return -1; }
int32_t planck_xtest_display_size(uint64_t handle, int32_t *out_w, int32_t *out_h) { return -1; }
int32_t planck_xtest_fake_key(uint64_t handle, uint32_t keycode, int32_t press) { return -1; }
int32_t planck_xtest_fake_button(uint64_t handle, uint32_t button, int32_t press) { return -1; }
int32_t planck_xtest_fake_motion(uint64_t handle, int32_t x, int32_t y) { return -1; }
int32_t planck_xtest_fake_relative(uint64_t handle, int32_t dx, int32_t dy) { return -1; }
int32_t planck_xtest_flush(uint64_t handle) { return -1; }
int32_t planck_xtest_sync(uint64_t handle) { return -1; }
int32_t planck_xtest_close(uint64_t handle) { return -1; }
int32_t planck_portal_open(
    const uint8_t *session_tok,
    size_t session_tok_len,
    const uint8_t *t1,
    size_t t1_len,
    const uint8_t *t2,
    size_t t2_len,
    const uint8_t *t3,
    size_t t3_len,
    uint64_t *out_handle
) { return -1; }
int32_t planck_portal_notify_key(uint64_t handle, int32_t keycode, uint32_t state) { return -1; }
int32_t planck_portal_notify_motion(uint64_t handle, double dx, double dy) { return -1; }
int32_t planck_portal_notify_button(uint64_t handle, int32_t button, uint32_t state) { return -1; }
int32_t planck_portal_notify_axis_discrete(uint64_t handle, uint32_t axis, int32_t steps) { return -1; }
int32_t planck_portal_close(uint64_t handle) { return -1; }
