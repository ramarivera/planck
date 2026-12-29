// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
// Non-Linux builds link the same ABI. Never report success for a Linux backend.
#include <stddef.h>
#include <stdint.h>

int32_t planck_evdev_open(
    const uint8_t *path,
    size_t path_len,
    int32_t mode,
    int32_t nonblock,
    int32_t *out_fd
) { return -1; }
int32_t planck_evdev_close(int32_t fd) { return -1; }
int32_t planck_evdev_read(int32_t fd, uint8_t *buf, size_t len, uint64_t *out_n) { return -1; }
int32_t planck_evdev_write(int32_t fd, const uint8_t *buf, size_t len, uint64_t *out_n) { return -1; }
int32_t planck_evdev_ioctl_int(int32_t fd, uint64_t req, uint64_t arg) { return -1; }
int32_t planck_evdev_ioctl_buf(int32_t fd, uint64_t req, uint8_t *buf, size_t len) { return -1; }
int32_t planck_evdev_poll_read(int32_t fd, int32_t timeout_ms, int32_t *out_ready) { return -1; }
