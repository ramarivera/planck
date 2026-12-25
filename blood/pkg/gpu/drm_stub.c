// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

// Portable non-Linux stub for `planck.gpu` (`drm_shim.c` companion).

#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#include <sys/stat.h>
#endif

#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

int32_t planck_gpu_stat_rdev(
    const uint8_t *path,
    size_t path_len,
    uint64_t *rdev_out
) {
    if (!rdev_out || !path || path_len == 0 || path_len >= 512) {
        return -EINVAL;
    }
#if defined(_WIN32)
    *rdev_out = 0;
    return -ENOSYS;
#else
    char cpath[512];
    for (size_t i = 0; i < path_len; i++) {
        if (path[i] == 0) {
            return -EINVAL;
        }
    }
    memcpy(cpath, path, path_len);
    cpath[path_len] = '\0';
    struct stat st;
    if (stat(cpath, &st) != 0) {
        return -errno;
    }
    *rdev_out = (uint64_t)st.st_rdev;
    return 0;
#endif
}

int32_t planck_gpu_drm_driver_info(
    const uint8_t *path,
    size_t path_len,
    uint8_t *name_out,
    size_t name_cap,
    size_t *name_len_out,
    uint8_t *desc_out,
    size_t desc_cap,
    size_t *desc_len_out
) {
    (void)path;
    (void)path_len;
    (void)name_out;
    (void)name_cap;
    (void)desc_out;
    (void)desc_cap;
    if (name_len_out) *name_len_out = 0;
    if (desc_len_out) *desc_len_out = 0;
    return -ENOSYS;
}
