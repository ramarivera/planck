/* Narrow C11 shim for Linux evdev and uinput syscalls (open/close/read/write/ioctl/poll).
 * Keeps variadic ioctl calls and EINTR retries out of Blood while returning
 * normalized positive errno codes (0 on success). */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

static int32_t normalize_errno(int err) {
#if defined(EWOULDBLOCK) && EWOULDBLOCK != EAGAIN
    if (err == EWOULDBLOCK) return EAGAIN;
#endif
    return (int32_t)(err > 0 ? err : EINVAL);
}

int32_t planck_evdev_open(
    const uint8_t *path,
    size_t path_len,
    int32_t mode,
    int32_t nonblock,
    int32_t *out_fd
) {
    if (out_fd == NULL) return EINVAL;
    *out_fd = -1;
    if (path == NULL || path_len == 0 || path_len >= 4096) return EINVAL;
    for (size_t i = 0; i < path_len; ++i) {
        if (path[i] == 0) return EINVAL;
    }
    char cpath[4096];
    memcpy(cpath, path, path_len);
    cpath[path_len] = '\0';

    int flags = O_CLOEXEC;
    if (mode == 0) {
        flags |= O_RDONLY;
    } else if (mode == 1) {
        flags |= O_WRONLY;
    } else if (mode == 2) {
        flags |= O_RDWR;
    } else {
        return EINVAL;
    }
    if (nonblock != 0) {
        flags |= O_NONBLOCK;
    }

    for (;;) {
        int fd = open(cpath, flags, 0);
        if (fd >= 0) {
            *out_fd = (int32_t)fd;
            return 0;
        }
        int err = errno;
        if (err == EINTR) continue;
        return normalize_errno(err);
    }
}

int32_t planck_evdev_close(int32_t fd) {
    if (fd < 0) return 0;
    if (close((int)fd) == 0) return 0;
    return normalize_errno(errno);
}

int32_t planck_evdev_read(int32_t fd, uint8_t *buf, size_t len, uint64_t *out_n) {
    if (out_n == NULL) return EINVAL;
    *out_n = 0;
    if (len == 0) return 0;
    if (buf == NULL) return EINVAL;
    for (;;) {
        ssize_t n = read((int)fd, buf, len);
        if (n >= 0) {
            *out_n = (uint64_t)n;
            return 0;
        }
        int err = errno;
        if (err == EINTR) continue;
        return normalize_errno(err);
    }
}

int32_t planck_evdev_write(int32_t fd, const uint8_t *buf, size_t len, uint64_t *out_n) {
    if (out_n == NULL) return EINVAL;
    *out_n = 0;
    if (len == 0) return 0;
    if (buf == NULL) return EINVAL;
    for (;;) {
        ssize_t n = write((int)fd, buf, len);
        if (n >= 0) {
            *out_n = (uint64_t)n;
            return 0;
        }
        int err = errno;
        if (err == EINTR) continue;
        return normalize_errno(err);
    }
}

int32_t planck_evdev_ioctl_int(int32_t fd, uint64_t req, uint64_t arg) {
    for (;;) {
        if (ioctl((int)fd, (unsigned long)req, (uintptr_t)arg) == 0) {
            return 0;
        }
        int err = errno;
        if (err == EINTR) continue;
        return normalize_errno(err);
    }
}

int32_t planck_evdev_ioctl_buf(int32_t fd, uint64_t req, uint8_t *buf, size_t len) {
    void *ptr = (len == 0) ? NULL : (void *)buf;
    for (;;) {
        /* EVIOCGNAME, EVIOCGBIT and EVIOCGKEY return byte counts. */
        if (ioctl((int)fd, (unsigned long)req, ptr) >= 0) {
            return 0;
        }
        int err = errno;
        if (err == EINTR) continue;
        return normalize_errno(err);
    }
}

int32_t planck_evdev_poll_read(int32_t fd, int32_t timeout_ms, int32_t *out_ready) {
    if (out_ready == NULL) return EINVAL;
    *out_ready = 0;
    struct pollfd pfd;
    pfd.fd = (int)fd;
    pfd.events = POLLIN;
    pfd.revents = 0;
    for (;;) {
        int rc = poll(&pfd, 1, (int)timeout_ms);
        if (rc >= 0) {
            *out_ready = (rc > 0 && (pfd.revents & POLLIN) != 0) ? 1 : 0;
            return 0;
        }
        int err = errno;
        if (err == EINTR) continue;
        return normalize_errno(err);
    }
}
