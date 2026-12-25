// Copyright Planck Contributors
// SPDX-License-Identifier: Apache-2.0

#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <xf86drm.h>

static int copy_path_cstr(const uint8_t *path, size_t path_len, char *out, size_t out_cap) {
    if (!path || path_len == 0 || path_len >= out_cap) {
        return -1;
    }
    for (size_t i = 0; i < path_len; i++) {
        if (path[i] == 0) {
            return -1;
        }
    }
    memcpy(out, path, path_len);
    out[path_len] = '\0';
    return 0;
}

static size_t copy_str_out(const char *src, uint8_t *dst, size_t dst_cap) {
    if (!src || !dst || dst_cap == 0) {
        return 0;
    }
    size_t n = strlen(src);
    if (n > dst_cap) {
        n = dst_cap;
    }
    memcpy(dst, src, n);
    return n;
}

/// Returns 0 on success and stores `st.st_rdev` in `*rdev_out`, or -errno on failure.
int32_t planck_gpu_stat_rdev(
    const uint8_t *path,
    size_t path_len,
    uint64_t *rdev_out
) {
    if (!rdev_out) {
        return -EINVAL;
    }
    char cpath[512];
    if (copy_path_cstr(path, path_len, cpath, sizeof(cpath)) != 0) {
        return -EINVAL;
    }
    struct stat st;
    if (stat(cpath, &st) != 0) {
        return -errno;
    }
    *rdev_out = (uint64_t)st.st_rdev;
    return 0;
}

/// Opens a DRM device node read-only/read-write and queries libdrm `drmGetVersion`
/// for its kernel driver name (e.g. "amdgpu", "i915") and description.
/// Returns 0 on success, or negative errno / -1 if the path is not a DRM node.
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
    if (name_len_out) {
        *name_len_out = 0;
    }
    if (desc_len_out) {
        *desc_len_out = 0;
    }
    char cpath[512];
    if (copy_path_cstr(path, path_len, cpath, sizeof(cpath)) != 0) {
        return -EINVAL;
    }
    int fd = open(cpath, O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        fd = open(cpath, O_RDONLY | O_CLOEXEC);
        if (fd < 0) {
            return -errno;
        }
    }
    drmVersionPtr ver = drmGetVersion(fd);
    close(fd);
    if (!ver) {
        return -ENODEV;
    }
    if (name_len_out) {
        *name_len_out = copy_str_out(ver->name, name_out, name_cap);
    }
    if (desc_len_out) {
        *desc_len_out = copy_str_out(ver->desc, desc_out, desc_cap);
    }
    drmFreeVersion(ver);
    return 0;
}
