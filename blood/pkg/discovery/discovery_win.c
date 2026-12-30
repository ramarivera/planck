/*
 * Copyright (c) Planck contributors. Licensed under the Apache License, Version 2.0.
 *
 * Windows WinSock2 + IP Helper socket option & interface-broadcast helpers for planck.discovery:
 * - SO_BROADCAST for UDP LAN discovery probes/announcements
 * - binding a shared discovery port with SO_REUSEADDR
 * - GetAdaptersAddresses enumeration of up, non-loopback IPv4 interfaces with prefix < 31
 */
#ifdef _WIN32

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static int wsa_to_errno(int wsa) {
    switch (wsa) {
        case WSAEINVAL:
            return EINVAL;
        case WSAEBADF:
        case WSAENOTSOCK:
            return EBADF;
        case WSAEACCES:
            return EACCES;
        case WSAEADDRINUSE:
            return EADDRINUSE;
        case WSA_NOT_ENOUGH_MEMORY:
        case WSAENOBUFS:
            return ENOMEM;
        default:
            return EIO;
    }
}

int32_t planck_disc_enable_broadcast(uint64_t fd) {
    SOCKET s = (SOCKET)(uintptr_t)fd;
    if (s == INVALID_SOCKET) {
        errno = EBADF;
        return -1;
    }
    BOOL one = TRUE;
    if (setsockopt(s, SOL_SOCKET, SO_BROADCAST, (const char *)&one, (int)sizeof(one)) != 0) {
        errno = wsa_to_errno(WSAGetLastError());
        return -1;
    }
    return 0;
}

/* planck_disc_bind_shared does both steps here. */
int32_t planck_disc_enable_reuse(uint64_t fd) {
    (void)fd;
    errno = EINVAL;
    return -1;
}

/*
 * Binds a port that other sockets may share, as Go's shareAddr does. Blood's
 * own bind sets SO_EXCLUSIVEADDRUSE, which excludes SO_REUSEADDR. A program
 * that holds the port without sharing it still keeps it.
 */
int32_t planck_disc_bind_shared(uint64_t fd, const uint8_t *ip, size_t ip_len, uint32_t port, uint32_t scope) {
    SOCKET s = (SOCKET)(uintptr_t)fd;
    struct sockaddr_storage at;
    int at_len;
    memset(&at, 0, sizeof(at));
    if (s == INVALID_SOCKET || ip == NULL || port > 65535u) {
        errno = EINVAL;
        return -1;
    }
    if (ip_len == 4) {
        struct sockaddr_in *in = (struct sockaddr_in *)&at;
        in->sin_family = AF_INET;
        in->sin_port = htons((u_short)port);
        memcpy(&in->sin_addr, ip, 4);
        at_len = (int)sizeof(*in);
    } else if (ip_len == 16) {
        struct sockaddr_in6 *in6 = (struct sockaddr_in6 *)&at;
        in6->sin6_family = AF_INET6;
        in6->sin6_port = htons((u_short)port);
        in6->sin6_scope_id = scope;
        memcpy(&in6->sin6_addr, ip, 16);
        at_len = (int)sizeof(*in6);
    } else {
        errno = EINVAL;
        return -1;
    }
    BOOL one = TRUE;
    if (setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char *)&one, (int)sizeof(one)) != 0 ||
        bind(s, (const struct sockaddr *)&at, at_len) != 0) {
        errno = wsa_to_errno(WSAGetLastError());
        return -1;
    }
    return 0;
}

/*
 * Writes 5-byte records [ip0, ip1, ip2, ip3, prefix_bits] for each up,
 * broadcast-capable, non-loopback IPv4 interface with prefix_bits < 31.
 * Returns total bytes written (multiple of 5), or -1 on error.
 */
int32_t planck_disc_broadcast_addrs(uint8_t *out_ptr, size_t out_len) {
    if (out_ptr == NULL && out_len > 0) {
        errno = EINVAL;
        return -1;
    }
    ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    ULONG sz = 16384u;
    IP_ADAPTER_ADDRESSES *list = NULL;
    for (int attempt = 0; attempt < 4; attempt++) {
        if (sz > (16u * 1024u * 1024u)) {
            errno = ENOMEM;
            return -1;
        }
        list = (IP_ADAPTER_ADDRESSES *)malloc(sz);
        if (!list) {
            errno = ENOMEM;
            return -1;
        }
        ULONG rc = GetAdaptersAddresses(AF_INET, flags, NULL, list, &sz);
        if (rc == ERROR_SUCCESS) {
            break;
        }
        free(list);
        list = NULL;
        if (rc != ERROR_BUFFER_OVERFLOW) {
            errno = EIO;
            return -1;
        }
    }
    if (!list) {
        errno = EIO;
        return -1;
    }

    size_t written = 0;
    for (IP_ADAPTER_ADDRESSES *a = list; a != NULL; a = a->Next) {
        if (a->OperStatus != IfOperStatusUp) {
            continue;
        }
        if (a->IfType == IF_TYPE_SOFTWARE_LOOPBACK ||
            a->IfType == IF_TYPE_TUNNEL ||
            a->IfType == IF_TYPE_PPP) {
            continue;
        }
        for (IP_ADAPTER_UNICAST_ADDRESS *ua = a->FirstUnicastAddress; ua != NULL; ua = ua->Next) {
            if (!ua->Address.lpSockaddr || ua->Address.lpSockaddr->sa_family != AF_INET) {
                continue;
            }
            uint8_t bits = ua->OnLinkPrefixLength;
            if (bits >= 31u) {
                continue;
            }
            if (written + 5u > out_len) {
                free(list);
                return (int32_t)written;
            }
            const struct sockaddr_in *sin = (const struct sockaddr_in *)ua->Address.lpSockaddr;
            memcpy(out_ptr + written, &sin->sin_addr.s_addr, 4u);
            out_ptr[written + 4u] = bits;
            written += 5u;
        }
    }

    free(list);
    return (int32_t)written;
}

#else
typedef int planck_disc_win_non_windows_tu;
#endif
