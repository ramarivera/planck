/*
 * Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
 *
 * What the media socket needs on Windows and nowhere else:
 * - A wait for a datagram that ends on time. The waits with a timeout in
 *   milliseconds end on the 15.6 ms clock tick, up to two pictures late at 120 a
 *   second.
 * - Runs of datagrams in one call (UDP_SEND_MSG_SIZE, as Go's pkg/transport/gso.go).
 *   One call each costs 4 to 6 us, about 0.1 ms for a picture of 40 KB.
 */

#include <stddef.h>
#include <stdint.h>

#ifdef _WIN32

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mswsock.h>
#include <windows.h>
#include <stdlib.h>
#include <string.h>

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif
#ifndef UDP_SEND_MSG_SIZE
#define UDP_SEND_MSG_SIZE 2
#endif

typedef struct {
    SOCKET s;
    HANDLE readable;
    HANDLE timer;
} waiter_t;

static uint64_t qpc_ns(void) {
    LARGE_INTEGER f, t;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t);
    uint64_t hz = (uint64_t)f.QuadPart, n = (uint64_t)t.QuadPart;
    return n / hz * 1000000000ULL + n % hz * 1000000000ULL / hz;
}

void planck_udp_waiter_close(uint64_t raw) {
    waiter_t *w = (waiter_t *)(uintptr_t)raw;
    if (!w) return;
    if (w->readable) {
        (void)WSAEventSelect(w->s, NULL, 0);
        CloseHandle(w->readable);
    }
    if (w->timer) CloseHandle(w->timer);
    free(w);
}

/* 0 when Windows has no such timer (before 10 1803): wait the old way then. */
uint64_t planck_udp_waiter_open(uint64_t fd) {
    waiter_t *w = (waiter_t *)calloc(1, sizeof(*w));
    if (!w) return 0;
    w->s = (SOCKET)(uintptr_t)fd;
    w->timer = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    HANDLE readable = w->timer ? CreateEventW(NULL, TRUE, FALSE, NULL) : NULL;
    if (readable && WSAEventSelect(w->s, readable, FD_READ) == 0) {
        w->readable = readable;
        return (uint64_t)(uintptr_t)w;
    }
    if (readable) CloseHandle(readable);
    planck_udp_waiter_close((uint64_t)(uintptr_t)w);
    return 0;
}

/* Clears the event of a datagram that is about to be read. */
static int32_t seen_readable(waiter_t *w) {
    WSANETWORKEVENTS seen;
    (void)WSAEnumNetworkEvents(w->s, w->readable, &seen);
    return 1;
}

static BOOL start_timer(waiter_t *w, uint64_t wait_ns) {
    LARGE_INTEGER due;
    due.QuadPart = -(LONGLONG)((wait_ns + 99u) / 100u);
    return SetWaitableTimer(w->timer, &due, 0, NULL, NULL, FALSE);
}

/* The same for the thread of a window, which also wakes for its messages. */
int32_t planck_udp_waiter_wait_window(uint64_t raw, uint64_t wait_ns) {
    waiter_t *w = (waiter_t *)(uintptr_t)raw;
    if (!w || wait_ns == 0 || !start_timer(w, wait_ns)) return 0;
    HANDLE both[2] = { w->readable, w->timer };
    DWORD got = MsgWaitForMultipleObjectsEx(2, both, 100, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    return got == WAIT_OBJECT_0 ? seen_readable(w) : 0;
}

/* Waits up to wait_ns for a datagram: 1 when there is one. With precise it never
 * sleeps, for the last stretch before a moment that must not be missed. */
int32_t planck_udp_waiter_wait(uint64_t raw, uint64_t wait_ns, uint32_t precise) {
    waiter_t *w = (waiter_t *)(uintptr_t)raw;
    if (!w || wait_ns == 0) return 0;
    DWORD got = WAIT_TIMEOUT;
    if (precise) {
        uint64_t end = qpc_ns() + wait_ns;
        while (got != WAIT_OBJECT_0 && qpc_ns() < end) {
            uint64_t look = qpc_ns() + 20000u;
            got = WaitForSingleObject(w->readable, 0);
            while (got != WAIT_OBJECT_0 && qpc_ns() < look && qpc_ns() < end) YieldProcessor();
        }
    } else {
        HANDLE both[2] = { w->readable, w->timer };
        if (!start_timer(w, wait_ns)) return 0;
        got = WaitForMultipleObjects(2, both, FALSE, 100);
    }
    return got == WAIT_OBJECT_0 ? seen_readable(w) : 0;
}

/* 1 once Windows said it can't send several datagrams in one call. */
static volatile LONG no_trains = 0;

int32_t planck_udp_trains_off(void) { return no_trains != 0; }

/* Sends the first datagrams of a batch in one call, those of equal length and one
 * shorter at the end. Returns how many went out, 0 to send the first by itself,
 * -1 when the socket takes no more now, and -2 to send this whole batch one by one. */
int32_t planck_udp_send_train(
    uint64_t fd, const void *to, int32_t to_len, const uint8_t *buf, const uint32_t *lens, size_t count
) {
    SOCKET s = (SOCKET)(uintptr_t)fd;
    if (count < 2 || no_trains) return 0;
    size_t n = 1, bytes = lens[0];
    /* Windows refuses more than 64 KiB. */
    while (n < count && lens[n] <= lens[0] && lens[n - 1] == lens[0] && bytes + lens[n] <= 63u * 1024u) bytes += lens[n++];
    if (n < 2 || lens[0] == 0) return 0;
    DWORD size = 0;
    int size_len = (int)sizeof(size);
    if (getsockopt(s, IPPROTO_UDP, UDP_SEND_MSG_SIZE, (char *)&size, &size_len) != 0) {
        /* Before Windows 10 1809 the whole train would go as one datagram. */
        InterlockedExchange(&no_trains, 1);
        return 0;
    }
    WSABUF data = { (ULONG)bytes, (CHAR *)(uintptr_t)buf };
    union {
        WSACMSGHDR align;
        char room[WSA_CMSG_SPACE(sizeof(DWORD))];
    } control;
    memset(&control, 0, sizeof(control));
    WSAMSG msg;
    memset(&msg, 0, sizeof(msg));
    msg.name = (LPSOCKADDR)(uintptr_t)to;
    msg.namelen = to ? to_len : 0;
    msg.lpBuffers = &data;
    msg.dwBufferCount = 1;
    msg.Control.buf = control.room;
    msg.Control.len = (ULONG)sizeof(control.room);
    WSACMSGHDR *c = WSA_CMSG_FIRSTHDR(&msg);
    c->cmsg_level = IPPROTO_UDP;
    c->cmsg_type = UDP_SEND_MSG_SIZE;
    c->cmsg_len = WSA_CMSG_LEN(sizeof(DWORD));
    *(DWORD *)(void *)WSA_CMSG_DATA(c) = lens[0];
    DWORD sent = 0;
    if (WSASendMsg(s, &msg, 0, &sent, NULL, NULL) == 0) return (int32_t)n;
    int err = WSAGetLastError();
    if (err == WSAEWOULDBLOCK || err == WSAENOBUFS || err == WSAEINTR) return -1;
    /* Any other error may be the network's, which can be back for the next batch. */
    if (err == WSAEINVAL || err == WSAEOPNOTSUPP || err == WSAENOPROTOOPT) InterlockedExchange(&no_trains, 1);
    return -2;
}

#else

int32_t planck_udp_trains_off(void) { return 0; }
uint64_t planck_udp_waiter_open(uint64_t fd) { (void)fd; return 0; }
int32_t planck_udp_waiter_wait(uint64_t w, uint64_t wait_ns, uint32_t precise) {
    (void)w; (void)wait_ns; (void)precise;
    return 0;
}
int32_t planck_udp_waiter_wait_window(uint64_t w, uint64_t wait_ns) {
    (void)w; (void)wait_ns;
    return 0;
}
void planck_udp_waiter_close(uint64_t w) { (void)w; }

#endif
