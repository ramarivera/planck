/* Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0. */

/* Sends stdout and stderr to a file for planck-host run -log-file. */
#if !defined(_WIN32)
#  ifndef _POSIX_C_SOURCE
#    define _POSIX_C_SOURCE 200809L
#  endif
#endif

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#  include <fcntl.h>
#  include <io.h>
#else
#  include <fcntl.h>
#  include <unistd.h>
#endif

/* 0 when both streams append to path. */
int32_t planck_host_log_to(const uint8_t *path, size_t len) {
    if (len == 0 || len > 32000) {
        return -1;
    }
#if defined(_WIN32)
    int32_t rc = -1;
    wchar_t *w = (wchar_t *)calloc(len + 1, sizeof(wchar_t));
    if (w && MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)path, (int)len, w, (int)len) > 0) {
        HANDLE h = CreateFileW(w, FILE_APPEND_DATA | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        int fd = h == INVALID_HANDLE_VALUE ? -1 : _open_osfhandle((intptr_t)h, _O_APPEND | _O_BINARY);
        if (fd >= 0) {
            /* The C runtime's streams, then the handles that everything else
             * asks Windows for, such as a crash message. */
            if (_dup2(fd, 1) == 0 && _dup2(fd, 2) == 0 &&
                SetStdHandle(STD_OUTPUT_HANDLE, h) && SetStdHandle(STD_ERROR_HANDLE, h)) {
                rc = 0;
            }
        } else if (h != INVALID_HANDLE_VALUE) {
            CloseHandle(h);
        }
    }
    free(w);
    return rc;
#else
    int32_t rc = -1;
    char *p = (char *)calloc(len + 1, 1);
    if (p) {
        memcpy(p, path, len);
        int fd = open(p, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0600);
        if (fd >= 0) {
            if (dup2(fd, 1) == 1 && dup2(fd, 2) == 2) {
                rc = 0;
            }
            if (fd > 2) {
                close(fd);
            }
        }
    }
    free(p);
    return rc;
#endif
}
