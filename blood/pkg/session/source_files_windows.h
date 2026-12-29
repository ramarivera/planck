/* Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdlib.h>
#include <string.h>

int32_t planck_src_windows(void) { return 1; }

struct source_listing {
    HANDLE directory, search;
    WIN32_FIND_DATAW data;
    int first;
};

void planck_src_free(uint64_t handle) {
    struct source_listing *l = (struct source_listing *)(uintptr_t)handle;
    if (l->search != INVALID_HANDLE_VALUE) FindClose(l->search);
    CloseHandle(l->directory);
    free(l);
}

int32_t planck_src_next(uint64_t handle, uint8_t *buf, size_t cap) {
    struct source_listing *l = (struct source_listing *)(uintptr_t)handle;
    if (l->search == INVALID_HANDLE_VALUE) return 0;
    for (;;) {
        if (!l->first && !FindNextFileW(l->search, &l->data))
            return GetLastError() == ERROR_NO_MORE_FILES ? 0 : -1;
        l->first = 0;
        const WCHAR *name = l->data.cFileName;
        if (!wcscmp(name, L".") || !wcscmp(name, L"..")) continue;
        int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, name, (int)wcslen(name),
                                    (char *)buf, (int)cap, NULL, NULL);
        return n > 0 ? n : -1;
    }
}

/* Accept absolute drive paths. Use extended wide paths for exact names, and
   hold each ancestor without delete sharing while opening the next component. */
static int64_t inspect(const uint8_t *path, size_t len, uint64_t *dev, uint64_t *ino,
                       uint64_t *size, uint64_t *listing) {
    if (len < 4 || len > 131072 || memchr(path, 0, len) || path[1] != ':' ||
        path[2] != '\\' || !((path[0] >= 'a' && path[0] <= 'z') ||
                             (path[0] >= 'A' && path[0] <= 'Z'))) return -1;
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)path, (int)len, NULL, 0);
    if (!n || n > 32760) return -1;
    WCHAR *wide = calloc(n + 7, sizeof(WCHAR));
    HANDLE *parents = calloc(n, sizeof(HANDLE));
    int count = 0;
    int64_t result = -1;
    if (!wide || !parents) goto done;
    memcpy(wide, L"\\\\?\\", 4 * sizeof(WCHAR));
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)path, (int)len, wide + 4, n))
        goto done;
    for (WCHAR *part = wide + 7; ; ) {
        WCHAR *end = wcschr(part, L'\\');
        if (end) *end = 0;
        if (!*part || !wcscmp(part, L".") || !wcscmp(part, L"..") || wcspbrk(part, L"/:*?\"<>|"))
            goto done;
        HANDLE h = CreateFileW(wide, end || listing ? FILE_READ_ATTRIBUTES : GENERIC_READ,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                               FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
        if (h == INVALID_HANDLE_VALUE) goto done;
        parents[count++] = h;
        BY_HANDLE_FILE_INFORMATION info;
        if (!GetFileInformationByHandle(h, &info) || GetFileType(h) != FILE_TYPE_DISK ||
            (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE))) goto done;
        int directory = (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        if (end) {
            if (!directory) goto done;
            *end = L'\\';
            part = end + 1;
            continue;
        }
        uint64_t id = ((uint64_t)info.nFileIndexHigh << 32) | info.nFileIndexLow;
        uint64_t bytes = ((uint64_t)info.nFileSizeHigh << 32) | info.nFileSizeLow;
        if (directory) {
            if (!listing) goto done;
            struct source_listing *l = calloc(1, sizeof(*l));
            if (!l) goto done;
            memcpy(wide + n + 4, L"\\*", 3 * sizeof(WCHAR));
            l->search = FindFirstFileW(wide, &l->data);
            if (l->search == INVALID_HANDLE_VALUE && GetLastError() != ERROR_FILE_NOT_FOUND) {
                free(l);
                goto done;
            }
            l->first = 1;
            l->directory = h;
            count--;
            *listing = (uintptr_t)l;
            result = 1;
        } else if (listing) {
            *dev = info.dwVolumeSerialNumber;
            *ino = id;
            *size = bytes;
            result = 0;
        } else if (*dev == info.dwVolumeSerialNumber && *ino == id && *size == bytes) {
            count--;
            result = (intptr_t)h;
        }
        break;
    }
done:
    while (count) CloseHandle(parents[--count]);
    free(parents);
    free(wide);
    return result;
}

int32_t planck_src_scan(const uint8_t *p, size_t n, uint64_t *d, uint64_t *i,
                        uint64_t *s, uint64_t *l) {
    return (int32_t)inspect(p, n, d, i, s, l);
}

int64_t planck_src_open(const uint8_t *p, size_t n, uint64_t d, uint64_t i, uint64_t s) {
    return inspect(p, n, &d, &i, &s, NULL);
}

int32_t planck_src_read(int64_t fd, uint8_t *buf, size_t n) {
    DWORD got;
    if (n > INT32_MAX || !ReadFile((HANDLE)(intptr_t)fd, buf, (DWORD)n, &got, NULL)) return -1;
    return (int32_t)got;
}

void planck_src_close(int64_t fd) { CloseHandle((HANDLE)(intptr_t)fd); }
