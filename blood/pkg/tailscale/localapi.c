// Copyright 2026 Planck Contributors. Licensed under Apache-2.0.
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
#include <stdint.h>
#include <stddef.h>

#ifdef _WIN32
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif
#include <windows.h>

int32_t planck_ts_open(uint64_t *out, uint32_t ms) {
    ULONGLONG start = GetTickCount64();
    for (;;) {
        HANDLE h = CreateFileW(
            L"\\\\.\\pipe\\ProtectedPrefix\\Administrators\\Tailscale\\tailscaled",
            GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING,
            FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, NULL);
        if (h != INVALID_HANDLE_VALUE) {
            *out = (uintptr_t)h;
            return 0;
        }
        if (GetLastError() != ERROR_PIPE_BUSY) return -1;
        ULONGLONG elapsed = GetTickCount64() - start;
        if (elapsed >= ms) return -2;
        Sleep(ms - elapsed < 10 ? (DWORD)(ms - elapsed) : 10);
        if (GetTickCount64() - start >= ms) return -2;
    }
}

void planck_ts_close(uint64_t h) { CloseHandle((HANDLE)(uintptr_t)h); }

int32_t planck_ts_io(uint64_t handle, uint8_t *buf, size_t len,
                     int32_t writing, uint32_t ms) {
    HANDLE h = (HANDLE)(uintptr_t)handle;
    OVERLAPPED op = {0};
    DWORD n = 0, err = 0;
    if (!len || len > INT32_MAX) return -1;
    op.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!op.hEvent) return -1;
    BOOL ok = writing ? WriteFile(h, buf, (DWORD)len, &n, &op)
                      : ReadFile(h, buf, (DWORD)len, &n, &op);
    if (!ok) err = GetLastError();
    if (err == ERROR_IO_PENDING) {
        DWORD wait = WaitForSingleObject(op.hEvent, ms);
        if (wait != WAIT_OBJECT_0) {
            // Cancellation can race completion. Drain even on ERROR_NOT_FOUND
            // before releasing the event, stack OVERLAPPED or borrowed buffer.
            CancelIoEx(h, &op);
            GetOverlappedResult(h, &op, &n, TRUE);
            CloseHandle(op.hEvent);
            return wait == WAIT_TIMEOUT ? -2 : -1;
        }
    }
    if (ok || err == ERROR_IO_PENDING || err == ERROR_MORE_DATA)
        err = GetOverlappedResult(h, &op, &n, TRUE) ? 0 : GetLastError();
    CloseHandle(op.hEvent);
    if (!writing && err == ERROR_BROKEN_PIPE) return 0;
    if (err && (writing || err != ERROR_MORE_DATA || !n)) return -1;
    return n <= len ? (int32_t)n : -1;
}
#else
int32_t planck_ts_open(uint64_t *h, uint32_t ms) {
    (void)h; (void)ms; return -1;
}
void planck_ts_close(uint64_t h) { (void)h; }
int32_t planck_ts_io(uint64_t h, uint8_t *b, size_t n, int32_t w, uint32_t ms) {
    (void)h; (void)b; (void)n; (void)w; (void)ms; return -1;
}
#endif

#ifdef __APPLE__
#include <fcntl.h>
#include <libproc.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static int port_number(const char *s, size_t n) {
    int port = 0;
    if (!n || n > 5) return 0;
    for (size_t i = 0; i < n; i++) {
        if (s[i] < '0' || s[i] > '9') return 0;
        port = port * 10 + s[i] - '0';
    }
    return port <= 65535 ? port : 0;
}

static int standalone(uint8_t *buf, size_t cap, uint32_t *port) {
    char digits[6], path[64];
    ssize_t n = readlink("/Library/Tailscale/ipnport", digits, sizeof digits);
    if (n <= 0 || !(*port = port_number(digits, (size_t)n))) return 0;
    snprintf(path, sizeof path, "/Library/Tailscale/sameuserproof-%.*s", (int)n, digits);
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return 0;
    struct stat st;
    int count = 0;
    if (!fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size > 0 &&
        (uint64_t)st.st_size < cap) {
        ssize_t got = read(fd, buf, cap);
        if (got == st.st_size) count = (int)got;
    }
    close(fd);
    return count;
}

// Inspect the same user's IPNExtension vnode names directly, without
// launching lsof or capturing unrelated process output.
static int app_store(uint8_t *buf, size_t cap, uint32_t *port, uint64_t end) {
    pid_t pids[4096];
    int bytes = proc_listpids(PROC_UID_ONLY, getuid(), pids, sizeof pids);
    const char marker[] = ".tailscale.ipn.macos/sameuserproof-";
    for (int i = 0; i < bytes / (int)sizeof(pid_t); i++) {
        if (clock_gettime_nsec_np(CLOCK_MONOTONIC) >= end) return 0;
        char name[256] = {0};
        int pid = pids[i];
        if (pid <= 0 || proc_name(pid, name, sizeof name) <= 0 ||
            strcmp(name, "IPNExtension")) continue;
        struct proc_fdinfo fds[1024];
        int size = proc_pidinfo(pid, PROC_PIDLISTFDS, 0, fds, sizeof fds);
        for (int j = 0; j < size / (int)sizeof(*fds); j++) {
            if (clock_gettime_nsec_np(CLOCK_MONOTONIC) >= end) return 0;
            if (fds[j].proc_fdtype != PROX_FDTYPE_VNODE) continue;
            struct vnode_fdinfowithpath info;
            if (proc_pidfdinfo(pid, fds[j].proc_fd, PROC_PIDFDVNODEPATHINFO,
                               &info, sizeof info) != (int)sizeof info) continue;
            char *path = info.pvip.vip_path;
            path[sizeof(info.pvip.vip_path)-1] = 0;
            char *s = strstr(path, marker);
            if (!s) continue;
            s += sizeof marker - 1;
            char *sep = strchr(s, '-');
            if (!sep || !(*port = port_number(s, sep - s))) continue;
            size_t len = strlen(++sep);
            if (!len || len >= cap || strchr(sep, '/')) continue;
            memcpy(buf, sep, len);
            return (int32_t)len;
        }
    }
    return 0;
}

int32_t planck_ts_discover(uint8_t *buf, size_t cap, uint32_t *port, uint32_t ms) {
    // An open proof identifies a running extension. Standalone files can
    // survive shutdown. Reserve at least half the request for fallback and I/O.
    uint64_t scan_ns = (ms > 200 ? 200 : ms) * 500000ULL;
    int n = app_store(buf, cap, port, clock_gettime_nsec_np(CLOCK_MONOTONIC) + scan_ns);
    return n ? n : standalone(buf, cap, port);
}
#else
int32_t planck_ts_discover(uint8_t *b, size_t n, uint32_t *p, uint32_t ms) {
    (void)b; (void)n; (void)p; (void)ms; return -1;
}
#endif
