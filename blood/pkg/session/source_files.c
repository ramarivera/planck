/* Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0. */
#ifndef _WIN32
#define _GNU_SOURCE 1
#define _POSIX_C_SOURCE 200809L
#if defined(__APPLE__)
/* The Darwin SDK hides O_NOFOLLOW in strict POSIX mode. */
#define _DARWIN_C_SOURCE 1
#endif
#define _FILE_OFFSET_BITS 64
#endif
#include <stddef.h>
#include <stdint.h>

#if defined(__unix__) || defined(__APPLE__)
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

int32_t planck_src_windows(void) { return 0; }

void planck_src_free(uint64_t handle) { closedir((DIR *)(uintptr_t)handle); }

int32_t planck_src_next(uint64_t handle, uint8_t *buf, size_t cap) {
    for (;;) {
        errno = 0;
        struct dirent *entry = readdir((DIR *)(uintptr_t)handle);
        if (!entry) return errno ? -1 : 0;
        const char *name = entry->d_name;
        if (!strcmp(name, ".") || !strcmp(name, "..")) continue;
        size_t n = strlen(name);
        if (!n || n > cap || strchr(name, '/')) return -1;
        memcpy(buf, name, n);
        return (int32_t)n;
    }
}

/* Return a pinned parent and leave the last component in *leaf. */
static int parent_fd(char **leaf) {
    int flags = O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
#if defined(O_PATH)
    flags |= O_PATH;
#elif defined(O_SEARCH)
    flags |= O_SEARCH;
#else
    flags |= O_RDONLY;
#endif
    int fd = open("/", flags);
    while (fd >= 0) {
        char *part = *leaf;
        char *slash = strchr(part, '/');
        if (slash) *slash = 0;
        if (!*part || !strcmp(part, ".") || !strcmp(part, "..")) {
            close(fd);
            return -1;
        }
        if (!slash) break;
        int child = openat(fd, part, flags);
        close(fd);
        fd = child;
        *leaf = slash + 1;
    }
    return fd;
}

/* Scan returns 0 for a file or 1 for a listing. Reopen returns an owned fd. */
static int inspect(const uint8_t *path, size_t n, uint64_t *dev, uint64_t *ino,
                   uint64_t *size, uint64_t *listing, int reopen) {
    if (n < 2 || path[0] != '/' || memchr(path, 0, n)) return -1;
    char *copy = malloc(n);
    if (!copy) return -1;
    memcpy(copy, path + 1, n - 1);
    copy[n - 1] = 0;
    char *leaf = copy;
    int parent = parent_fd(&leaf);
    int result = -1;
    struct stat st, actual;
    if (parent < 0) goto done;
    if (fstatat(parent, leaf, &st, AT_SYMLINK_NOFOLLOW)) goto done;
    int directory = S_ISDIR(st.st_mode);
    if (!directory && (!S_ISREG(st.st_mode) || st.st_size < 0)) goto done;
    if (reopen) {
        if (directory || *dev != (uint64_t)st.st_dev || *ino != (uint64_t)st.st_ino ||
            *size != (uint64_t)st.st_size) goto done;
    } else if (!directory) {
        *dev = (uint64_t)st.st_dev;
        *ino = (uint64_t)st.st_ino;
        *size = (uint64_t)st.st_size;
        result = 0;
        goto done;
    }
    int flags = O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK | O_NOCTTY;
    int fd = openat(parent, leaf, flags | (directory ? O_DIRECTORY : 0));
    if (fd < 0) goto done;
    if (fstat(fd, &actual) || actual.st_dev != st.st_dev || actual.st_ino != st.st_ino ||
        (directory ? !S_ISDIR(actual.st_mode) :
         (!S_ISREG(actual.st_mode) || actual.st_size != st.st_size))) {
        close(fd);
    } else if (directory) {
        DIR *dir = fdopendir(fd);
        if (dir) {
            *listing = (uintptr_t)dir;
            result = 1;
        } else {
            close(fd);
        }
    } else {
        result = fd;
    }
done:
    if (parent >= 0) close(parent);
    free(copy);
    return result;
}

int32_t planck_src_scan(const uint8_t *p, size_t n, uint64_t *d, uint64_t *i,
                        uint64_t *s, uint64_t *l) {
    return inspect(p, n, d, i, s, l, 0);
}

int64_t planck_src_open(const uint8_t *p, size_t n, uint64_t d, uint64_t i, uint64_t s) {
    return inspect(p, n, &d, &i, &s, NULL, 1);
}

int32_t planck_src_read(int64_t fd, uint8_t *buf, size_t n) {
    if (n > INT32_MAX) return -1;
    ssize_t r;
    do { r = read((int)fd, buf, n); } while (r < 0 && errno == EINTR);
    return (int32_t)r;
}

void planck_src_close(int64_t fd) { close((int)fd); }
#else
#include "source_files_windows.h"
#endif
