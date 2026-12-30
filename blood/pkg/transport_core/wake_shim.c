/*
 * Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
 *
 * Ends another thread's wait for a datagram: an event on Windows, an eventfd on
 * Linux and a pipe on macOS. It stays set until it is cleared.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <stdint.h>

#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

uint64_t planck_wake_open(void) { return (uint64_t)(uintptr_t)CreateEventW(NULL, TRUE, FALSE, NULL); }
void planck_wake_fire(uint64_t wake) { (void)SetEvent((HANDLE)(uintptr_t)wake); }
void planck_wake_clear(uint64_t wake) { (void)ResetEvent((HANDLE)(uintptr_t)wake); }
void planck_wake_close(uint64_t wake) { (void)CloseHandle((HANDLE)(uintptr_t)wake); }
int32_t planck_wake_fd(uint64_t wake) { (void)wake; return -1; }

#else

#include <fcntl.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/eventfd.h>
#endif

/* The end to read in the upper half and the one to write in the lower, plus one each. */
static uint64_t pack(int r, int w) { return ((uint64_t)(uint32_t)(r + 1) << 32) | (uint32_t)(w + 1); }
int32_t planck_wake_fd(uint64_t wake) { return (int32_t)(wake >> 32) - 1; }
static int write_end(uint64_t wake) { return (int)(uint32_t)wake - 1; }

uint64_t planck_wake_open(void) {
#ifdef __linux__
    int fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    return fd < 0 ? 0 : pack(fd, fd);
#else
    int p[2];
    if (pipe(p) != 0) return 0;
    for (int i = 0; i < 2; i++) {
        (void)fcntl(p[i], F_SETFL, O_NONBLOCK);
        (void)fcntl(p[i], F_SETFD, FD_CLOEXEC);
    }
    return pack(p[0], p[1]);
#endif
}

void planck_wake_fire(uint64_t wake) {
    uint64_t one = 1;
    /* A full pipe is set already. */
    ssize_t n = write(write_end(wake), &one, sizeof(one));
    (void)n;
}

void planck_wake_clear(uint64_t wake) {
    uint64_t sink[64];
    while (read(planck_wake_fd(wake), sink, sizeof(sink)) == (ssize_t)sizeof(sink)) {}
}

void planck_wake_close(uint64_t wake) {
    int r = planck_wake_fd(wake), w = write_end(wake);
    (void)close(r);
    if (w != r) (void)close(w);
}

#endif
