/* Copyright 2026 Planck Contributors. Licensed under Apache-2.0. */
/* The folder of the running program, whatever link or path started it. */
#ifdef __linux__
#define _DEFAULT_SOURCE
#endif
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#elif defined(__APPLE__)
#include <limits.h>
#include <mach-o/dyld.h>
#else
#include <unistd.h>
#endif

/* Writes it as UTF-8 without the last separator, and returns its length. 0 when it is not known or does not fit. */
int32_t planck_gui_program_dir(uint8_t *out, size_t cap) {
    char path[4096] = {0};
#ifdef _WIN32
    WCHAR wide[2048];
    DWORD n = GetModuleFileNameW(NULL, wide, 2048);
    if (!n || n >= 2048 || !WideCharToMultiByte(CP_UTF8, 0, wide, -1, path, sizeof path, NULL, NULL)) return 0;
    for (char *c = path; *c; c++) if (*c == '\\') *c = '/';
#elif defined(__APPLE__)
    char raw[PATH_MAX];
    uint32_t size = sizeof raw;
    if (_NSGetExecutablePath(raw, &size) != 0 || !realpath(raw, path)) return 0;
#else
    if (readlink("/proc/self/exe", path, sizeof path - 1) <= 0) return 0;
#endif
    char *end = strrchr(path, '/');
    size_t len = end ? (size_t)(end - path) : 0;
    if (!len || len > cap) return 0;
    memcpy(out, path, len);
    return (int32_t)len;
}
