/*
 * Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
 * Portions of batched UDP I/O adapted from anomalyco/blood pkg/quic/quic_shim.c,
 * Copyright (c) 2026 Anomaly (MIT License).
 *
 * Narrow C11 socket shim for `planck.transport_core`:
 * - Step-down `SO_RCVBUF`/`SO_SNDBUF` sizing (`8/6/4/2/1 MiB`) + `getsockopt` readback
 *   (matching Planck Go `pkg/transport/sockbuf.go`).
 * - `SO_RCVTIMEO` setup for blocking media receive loops with periodic stop-flag wakeups.
 * - Batched UDP datagram transmission and reception (`sendmmsg`/`recvmmsg` on Linux,
 *   `sendmsg_x`/`recvmsg_x` on macOS, WinSock2 `WSAPoll` + `sendto`/`recvfrom` on Windows,
 *   POSIX `sendto`/`recvfrom` fallback).
 */

#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif

#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef _WIN32
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

typedef int pu_socklen_t;
typedef SOCKET pu_socket_t;
static int pu_to_sock(uint64_t fd, pu_socket_t *out) {
    SOCKET s = (SOCKET)(uintptr_t)fd;
    if (s == INVALID_SOCKET) return -1;
    *out = s;
    return 0;
}
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/uio.h>
#include <unistd.h>

typedef socklen_t pu_socklen_t;
typedef int pu_socket_t;
static int pu_to_sock(uint64_t fd, pu_socket_t *out) {
    if (fd > (uint64_t)INT_MAX) return -1;
    *out = (int)fd;
    return 0;
}
#endif

#define PU_OK               0
#define PU_ERR_INVALID_ARG -1
#define PU_ERR_IO          -2
#define PU_ERR_TIMEOUT     -3
#define PU_ERR_WOULD_BLOCK -4
#define PU_ERR_UNSUPPORTED -5

#define PU_UDP_BATCH_MAX   64u

#ifdef _WIN32
/* udp_windows_shim.c */
int32_t planck_udp_send_train(
    uint64_t fd, const void *to, int32_t to_len, const uint8_t *buf, const uint32_t *lens, size_t count);
#endif

int32_t planck_udp_dup_sender(uint64_t fd, uint64_t *out) {
#if !defined(_WIN32)
    pu_socket_t s;
    if (!out || pu_to_sock(fd, &s) != 0) return PU_ERR_INVALID_ARG;
    int copy;
    do {
        copy = fcntl(s, F_DUPFD_CLOEXEC, 0);
    } while (copy < 0 && errno == EINTR);
    if (copy < 0) return PU_ERR_IO;
    *out = (uint64_t)copy;
    return PU_OK;
#else
    pu_socket_t s;
    if (!out || pu_to_sock(fd, &s) != 0) return PU_ERR_INVALID_ARG;
    WSAPROTOCOL_INFOW info;
    if (WSADuplicateSocketW(s, GetCurrentProcessId(), &info) != 0) return PU_ERR_IO;
    SOCKET copy = WSASocketW(FROM_PROTOCOL_INFO, FROM_PROTOCOL_INFO, FROM_PROTOCOL_INFO, &info, 0,
                             WSA_FLAG_OVERLAPPED | WSA_FLAG_NO_HANDLE_INHERIT);
    if (copy == INVALID_SOCKET) return PU_ERR_IO;
    *out = (uint64_t)copy;
    return PU_OK;
#endif
}

void planck_udp_close_sender(uint64_t fd) {
#if !defined(_WIN32)
    pu_socket_t s;
    /* Never retry close, even on EINTR. */
    if (pu_to_sock(fd, &s) == 0) (void)close(s);
#else
    pu_socket_t s;
    if (pu_to_sock(fd, &s) == 0) (void)closesocket(s);
#endif
}

typedef struct {
    uint8_t ip[16];
    uint32_t scope_id;
    uint16_t port;
    uint8_t family; /* 4 = IPv4, 6 = IPv6 */
    uint8_t pad;
} pu_addr;

static const int PU_SOCKBUF_STEPS[5] = {
    8 * 1024 * 1024,
    6 * 1024 * 1024,
    4 * 1024 * 1024,
    2 * 1024 * 1024,
    1 * 1024 * 1024,
};

static int pu_addr_to_sockaddr(const pu_addr *a, struct sockaddr_storage *ss, pu_socklen_t *out_len) {
    memset(ss, 0, sizeof(*ss));
    if (a->family == 4) {
        struct sockaddr_in *s4 = (struct sockaddr_in *)ss;
        s4->sin_family = AF_INET;
        s4->sin_port = htons(a->port);
        memcpy(&s4->sin_addr, a->ip, 4);
#if defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__)
        s4->sin_len = (uint8_t)sizeof(struct sockaddr_in);
#endif
        *out_len = (pu_socklen_t)sizeof(struct sockaddr_in);
        return 0;
    } else if (a->family == 6) {
        struct sockaddr_in6 *s6 = (struct sockaddr_in6 *)ss;
        s6->sin6_family = AF_INET6;
        s6->sin6_port = htons(a->port);
        s6->sin6_scope_id = a->scope_id;
        memcpy(&s6->sin6_addr, a->ip, 16);
#if defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__)
        s6->sin6_len = (uint8_t)sizeof(struct sockaddr_in6);
#endif
        *out_len = (pu_socklen_t)sizeof(struct sockaddr_in6);
        return 0;
    }
    return -1;
}

static void pu_sockaddr_to_addr(const struct sockaddr *sa, pu_socklen_t salen, pu_addr *out) {
    memset(out, 0, sizeof(*out));
    if (!sa || salen < (pu_socklen_t)sizeof(struct sockaddr)) return;
    if (sa->sa_family == AF_INET && salen >= (pu_socklen_t)sizeof(struct sockaddr_in)) {
        struct sockaddr_in s4;
        memcpy(&s4, sa, sizeof(s4));
        out->family = 4;
        out->port = ntohs(s4.sin_port);
        memcpy(out->ip, &s4.sin_addr, 4);
    } else if (sa->sa_family == AF_INET6 && salen >= (pu_socklen_t)sizeof(struct sockaddr_in6)) {
        struct sockaddr_in6 s6;
        memcpy(&s6, sa, sizeof(s6));
        out->family = 6;
        out->port = ntohs(s6.sin6_port);
        out->scope_id = s6.sin6_scope_id;
        memcpy(out->ip, &s6.sin6_addr, 16);
    }
}

static int pu_step_down_sockopt(pu_socket_t s, int optname) {
    for (size_t i = 0; i < sizeof(PU_SOCKBUF_STEPS) / sizeof(PU_SOCKBUF_STEPS[0]); i++) {
        int val = PU_SOCKBUF_STEPS[i];
        if (setsockopt(s, SOL_SOCKET, optname, (const char *)&val, (pu_socklen_t)sizeof(val)) == 0) {
            return 0;
        }
    }
    return -1;
}

int32_t planck_udp_read_buffers(uint64_t fd, uint32_t *recv_out, uint32_t *send_out) {
    pu_socket_t s;
    if (pu_to_sock(fd, &s) != 0 || !recv_out || !send_out) return PU_ERR_INVALID_ARG;
    int rcv = 0;
    int snd = 0;
    pu_socklen_t rlen = (pu_socklen_t)sizeof(rcv);
    pu_socklen_t slen = (pu_socklen_t)sizeof(snd);
    if (getsockopt(s, SOL_SOCKET, SO_RCVBUF, (char *)&rcv, &rlen) != 0) return PU_ERR_IO;
    if (getsockopt(s, SOL_SOCKET, SO_SNDBUF, (char *)&snd, &slen) != 0) return PU_ERR_IO;
    *recv_out = rcv > 0 ? (uint32_t)rcv : 0u;
    *send_out = snd > 0 ? (uint32_t)snd : 0u;
    return PU_OK;
}

int32_t planck_udp_size_buffers(uint64_t fd, uint32_t *recv_out, uint32_t *send_out) {
    pu_socket_t s;
    if (pu_to_sock(fd, &s) != 0 || !recv_out || !send_out) return PU_ERR_INVALID_ARG;
    int rc_r = pu_step_down_sockopt(s, SO_RCVBUF);
    int rc_s = pu_step_down_sockopt(s, SO_SNDBUF);
    int32_t rd = planck_udp_read_buffers(fd, recv_out, send_out);
    if (rd != PU_OK) return rd;
    if (rc_r != 0 || rc_s != 0) return PU_ERR_IO;
    return PU_OK;
}

int32_t planck_udp_set_recv_timeout_ms(uint64_t fd, uint32_t timeout_ms) {
    pu_socket_t s;
    if (pu_to_sock(fd, &s) != 0) return PU_ERR_INVALID_ARG;
#ifdef _WIN32
    DWORD ms = (DWORD)timeout_ms;
    if (setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&ms, (int)sizeof(ms)) != 0) {
        return PU_ERR_IO;
    }
#else
    struct timeval tv;
    tv.tv_sec = (time_t)(timeout_ms / 1000u);
    tv.tv_usec = (suseconds_t)((timeout_ms % 1000u) * 1000u);
    if (setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, (socklen_t)sizeof(tv)) != 0) {
        return PU_ERR_IO;
    }
#endif
    return PU_OK;
}

#ifdef __APPLE__
#include <TargetConditionals.h>
#endif

/* The iOS SDK has no public sendmsg_x/recvmsg_x API. Use POSIX there. */
#if defined(__APPLE__) && TARGET_OS_OSX
struct pu_msghdr_x {
    void *msg_name;
    socklen_t msg_namelen;
    struct iovec *msg_iov;
    int msg_iovlen;
    void *msg_control;
    socklen_t msg_controllen;
    int msg_flags;
    size_t msg_datalen;
};
extern ssize_t sendmsg_x(int s, const struct pu_msghdr_x *msgp, unsigned int cnt, int flags);
extern ssize_t recvmsg_x(int s, struct pu_msghdr_x *msgp, unsigned int cnt, int flags);
#endif

int32_t planck_udp_send_batch(
    uint64_t fd,
    const pu_addr *remote,
    const uint8_t *buf,
    size_t buf_len,
    const uint32_t *lens,
    size_t count,
    size_t *sent_out
) {
    pu_socket_t s;
    if (pu_to_sock(fd, &s) != 0 || !remote || !buf || !lens || !sent_out) return PU_ERR_INVALID_ARG;
    *sent_out = 0;
    if (count == 0) return PU_OK;
    if (count > PU_UDP_BATCH_MAX) count = PU_UDP_BATCH_MAX;

#if !defined(__linux__)
    size_t total = 0;
    for (size_t i = 0; i < count; i++) {
        if ((size_t)lens[i] > buf_len - total) return PU_ERR_INVALID_ARG;
        total += (size_t)lens[i];
    }
#endif

    struct sockaddr_storage ss;
    pu_socklen_t slen = 0;
    void *msg_name = NULL;
    if (remote->family != 0) {
        if (pu_addr_to_sockaddr(remote, &ss, &slen) != 0) return PU_ERR_INVALID_ARG;
        msg_name = &ss;
    }

#if defined(__APPLE__) && TARGET_OS_OSX
    struct iovec iovs[PU_UDP_BATCH_MAX];
    struct pu_msghdr_x hdrs[PU_UDP_BATCH_MAX];
    size_t off = 0;
    for (size_t i = 0; i < count; i++) {
        iovs[i].iov_base = (void *)(buf + off);
        iovs[i].iov_len = lens[i];
        memset(&hdrs[i], 0, sizeof(hdrs[i]));
        hdrs[i].msg_name = msg_name;
        hdrs[i].msg_namelen = slen;
        hdrs[i].msg_iov = &iovs[i];
        hdrs[i].msg_iovlen = 1;
        off += lens[i];
    }
    ssize_t n = sendmsg_x(s, hdrs, (unsigned int)count, 0);
    if (n < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == ENOBUFS || errno == EINTR) {
            return PU_OK;
        }
        return PU_ERR_IO;
    }
    *sent_out = (size_t)n;
    return PU_OK;
#elif defined(__linux__)
    struct iovec iovs[PU_UDP_BATCH_MAX];
    struct mmsghdr hdrs[PU_UDP_BATCH_MAX];
    size_t off = 0;
    for (size_t i = 0; i < count; i++) {
        const size_t len = (size_t)lens[i];
        if (len > buf_len - off) return PU_ERR_INVALID_ARG;
        iovs[i].iov_base = (void *)(buf + off);
        iovs[i].iov_len = len;
        memset(&hdrs[i], 0, sizeof(hdrs[i]));
        hdrs[i].msg_hdr.msg_name = msg_name;
        hdrs[i].msg_hdr.msg_namelen = slen;
        hdrs[i].msg_hdr.msg_iov = &iovs[i];
        hdrs[i].msg_hdr.msg_iovlen = 1;
        off += len;
    }

    /* A positive result consumes exactly that prefix. Never replay it. */
    while (*sent_out < count) {
        int n = sendmmsg(s, hdrs + *sent_out,
                         (unsigned int)(count - *sent_out), MSG_DONTWAIT);
        if (n < 0) {
            /* Preserve sendmmsg's short success across retries. The caller
             * counts the accepted prefix and drops the remaining suffix. */
            if (*sent_out != 0 || errno == EAGAIN || errno == EWOULDBLOCK ||
                errno == ENOBUFS || errno == EINTR) return PU_OK;
            return PU_ERR_IO;
        }
        if (n == 0) break;
        *sent_out += (size_t)n;
    }
    return PU_OK;
#elif defined(_WIN32)
    size_t off = 0;
    size_t sent = 0;
    int trains = 1;
    for (size_t i = 0; i < count; i++) {
        if (lens[i] > (uint32_t)INT_MAX) return PU_ERR_INVALID_ARG;
        int32_t train = trains ? planck_udp_send_train(fd, msg_name, slen, buf + off, lens + i, count - i) : 0;
        if (train == -1) break;
        if (train < 0) trains = 0;
        if (train > 0) {
            for (int32_t k = 0; k < train; k++) off += lens[i + (size_t)k];
            i += (size_t)train - 1u;
            sent += (size_t)train;
            continue;
        }
        int n = msg_name
            ? sendto(s, (const char *)(buf + off), (int)lens[i], 0, (const struct sockaddr *)msg_name, slen)
            : send(s, (const char *)(buf + off), (int)lens[i], 0);
        if (n == SOCKET_ERROR) {
            int err = WSAGetLastError();
            if (err == WSAEWOULDBLOCK || err == WSAENOBUFS || err == WSAEINTR) {
                break;
            }
            return PU_ERR_IO;
        }
        off += lens[i];
        sent++;
    }
    *sent_out = sent;
    return PU_OK;
#else
    size_t off = 0;
    size_t sent = 0;
    for (size_t i = 0; i < count; i++) {
        ssize_t n = msg_name
            ? sendto(s, buf + off, lens[i], 0, (const struct sockaddr *)msg_name, slen)
            : send(s, buf + off, lens[i], 0);
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == ENOBUFS || errno == EINTR) {
                break;
            }
            return PU_ERR_IO;
        }
        off += lens[i];
        sent++;
    }
    *sent_out = sent;
    return PU_OK;
#endif
}

int32_t planck_udp_recv_batch(
    uint64_t fd,
    uint8_t *buf,
    size_t buf_len,
    size_t slot_stride,
    uint32_t *lens_out,
    pu_addr *addrs_out,
    size_t max_pkts,
    size_t *recv_out
) {
    pu_socket_t s;
    if (pu_to_sock(fd, &s) != 0 || !buf || slot_stride == 0 || !lens_out || !addrs_out || !recv_out) {
        return PU_ERR_INVALID_ARG;
    }
    *recv_out = 0;
    if (max_pkts == 0) return PU_OK;
    if (max_pkts > PU_UDP_BATCH_MAX) max_pkts = PU_UDP_BATCH_MAX;
    if (max_pkts > buf_len / slot_stride) return PU_ERR_INVALID_ARG;

    struct sockaddr_storage addrs[PU_UDP_BATCH_MAX];

#if defined(__APPLE__) && TARGET_OS_OSX
    struct iovec iovs[PU_UDP_BATCH_MAX];
    struct pu_msghdr_x hdrs[PU_UDP_BATCH_MAX];
    for (size_t i = 0; i < max_pkts; i++) {
        iovs[i].iov_base = buf + i * slot_stride;
        iovs[i].iov_len = slot_stride;
        memset(&hdrs[i], 0, sizeof(hdrs[i]));
        hdrs[i].msg_name = &addrs[i];
        hdrs[i].msg_namelen = (socklen_t)sizeof(addrs[i]);
        hdrs[i].msg_iov = &iovs[i];
        hdrs[i].msg_iovlen = 1;
    }
    ssize_t n = recvmsg_x(s, hdrs, (unsigned int)max_pkts, MSG_DONTWAIT);
    if (n < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) return PU_OK;
        return PU_ERR_IO;
    }
    for (ssize_t i = 0; i < n; i++) {
        lens_out[i] = (uint32_t)hdrs[i].msg_datalen;
        pu_sockaddr_to_addr((const struct sockaddr *)&addrs[i], hdrs[i].msg_namelen, &addrs_out[i]);
    }
    *recv_out = (size_t)n;
    return PU_OK;
#elif defined(__linux__)
    struct iovec iovs[PU_UDP_BATCH_MAX];
    struct mmsghdr hdrs[PU_UDP_BATCH_MAX];
    for (size_t i = 0; i < max_pkts; i++) {
        iovs[i].iov_base = buf + i * slot_stride;
        iovs[i].iov_len = slot_stride;
        memset(&hdrs[i], 0, sizeof(hdrs[i]));
        hdrs[i].msg_hdr.msg_name = &addrs[i];
        hdrs[i].msg_hdr.msg_namelen = (socklen_t)sizeof(addrs[i]);
        hdrs[i].msg_hdr.msg_iov = &iovs[i];
        hdrs[i].msg_hdr.msg_iovlen = 1;
    }
    int n = recvmmsg(s, hdrs, (unsigned int)max_pkts, MSG_DONTWAIT, NULL);
    if (n < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) return PU_OK;
        return PU_ERR_IO;
    }
    for (int i = 0; i < n; i++) {
        lens_out[i] = (uint32_t)hdrs[i].msg_len;
        pu_sockaddr_to_addr((const struct sockaddr *)&addrs[i], hdrs[i].msg_hdr.msg_namelen, &addrs_out[i]);
    }
    *recv_out = (size_t)n;
    return PU_OK;
#elif defined(_WIN32)
    int cap_i = slot_stride > (size_t)INT_MAX ? INT_MAX : (int)slot_stride;
    size_t got = 0;
    size_t skipped = 0;
    while (got < max_pkts) {
        WSAPOLLFD pfd;
        pfd.fd = s;
        pfd.events = POLLRDNORM;
        pfd.revents = 0;
        int pr = WSAPoll(&pfd, 1, 0);
        if (pr == 0) {
            break;
        }
        if (pr == SOCKET_ERROR) {
            if (got > 0) break;
            return PU_ERR_IO;
        }
        if ((pfd.revents & POLLRDNORM) == 0) {
            break;
        }
        pu_socklen_t alen = (pu_socklen_t)sizeof(addrs[got]);
        int n = recvfrom(s, (char *)(buf + got * slot_stride), cap_i, 0, (struct sockaddr *)&addrs[got], &alen);
        if (n == SOCKET_ERROR) {
            int err = WSAGetLastError();
            if (err == WSAEWOULDBLOCK || err == WSAETIMEDOUT || err == WSAEINTR) break;
            if (err == WSAEMSGSIZE || err == WSAECONNRESET) {
                /* Datagram was already consumed by WinSock (oversized/ICMP reset); drop and keep draining. */
                if (++skipped >= PU_UDP_BATCH_MAX) break;
                continue;
            }
            if (got > 0) break;
            return PU_ERR_IO;
        }
        lens_out[got] = (uint32_t)n;
        pu_sockaddr_to_addr((const struct sockaddr *)&addrs[got], alen, &addrs_out[got]);
        got++;
    }
    *recv_out = got;
    return PU_OK;
#else
    size_t got = 0;
    for (size_t i = 0; i < max_pkts; i++) {
        socklen_t alen = (socklen_t)sizeof(addrs[i]);
        ssize_t n = recvfrom(s, buf + i * slot_stride, slot_stride, MSG_DONTWAIT, (struct sockaddr *)&addrs[i], &alen);
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) break;
            if (got > 0) break;
            return PU_ERR_IO;
        }
        lens_out[got] = (uint32_t)n;
        pu_sockaddr_to_addr((const struct sockaddr *)&addrs[i], alen, &addrs_out[got]);
        got++;
    }
    *recv_out = got;
    return PU_OK;
#endif
}

int32_t planck_udp_recv_blocking(
    uint64_t fd,
    uint8_t *buf,
    size_t buf_cap,
    pu_addr *from_out,
    size_t *len_out
) {
    pu_socket_t s;
    if (pu_to_sock(fd, &s) != 0 || !buf || buf_cap == 0 || !from_out || !len_out) {
        return PU_ERR_INVALID_ARG;
    }
    *len_out = 0;
    memset(from_out, 0, sizeof(*from_out));
    struct sockaddr_storage ss;
    pu_socklen_t slen = (pu_socklen_t)sizeof(ss);
#ifdef _WIN32
    int cap_i = buf_cap > (size_t)INT_MAX ? INT_MAX : (int)buf_cap;
    for (size_t attempt = 0; attempt < 16u; attempt++) {
        slen = (pu_socklen_t)sizeof(ss);
        int n = recvfrom(s, (char *)buf, cap_i, 0, (struct sockaddr *)&ss, &slen);
        if (n == SOCKET_ERROR) {
            int err = WSAGetLastError();
            if (err == WSAETIMEDOUT || err == WSAEWOULDBLOCK || err == WSAEINTR) return PU_ERR_TIMEOUT;
            if (err == WSAEMSGSIZE || err == WSAECONNRESET) continue;
            return PU_ERR_IO;
        }
        pu_sockaddr_to_addr((const struct sockaddr *)&ss, slen, from_out);
        *len_out = (size_t)n;
        return PU_OK;
    }
    return PU_ERR_TIMEOUT;
#else
    ssize_t n = recvfrom(s, buf, buf_cap, 0, (struct sockaddr *)&ss, &slen);
    if (n < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK) return PU_ERR_TIMEOUT;
        if (errno == EINTR) return PU_ERR_TIMEOUT;
        return PU_ERR_IO;
    }
    pu_sockaddr_to_addr((const struct sockaddr *)&ss, slen, from_out);
    *len_out = (size_t)n;
    return PU_OK;
#endif
}
